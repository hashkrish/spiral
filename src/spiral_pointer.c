/* Pointer devices (libinput settings) and pointer constraints / relative motion. */
#include <libinput.h>
#include <math.h>
#include <stdlib.h>
#include <wlr/backend/libinput.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/util/region.h>
#include "spiral_internal.h"

struct spiral_pointer_dev {
    struct wl_list link;
    struct wlr_input_device *dev;
    struct wl_listener destroy;
};

struct spiral_constraint {
    struct spiral_server *server;
    struct wlr_pointer_constraint_v1 *wlr;
    struct wl_listener set_region;
    struct wl_listener destroy;
};

struct spiral_pointer {
    struct spiral_server *server;
    struct wl_list devices;
    struct wlr_pointer_constraints_v1 *constraints;
    struct wlr_relative_pointer_manager_v1 *relative;
    struct wlr_pointer_constraint_v1 *active;
    double origin_x, origin_y; /* layout position of the active surface */
    struct wl_listener new_constraint;
    struct wl_listener keyboard_focus;
};

/* --- libinput device settings --- */

static struct libinput_device *libinput_handle(struct wlr_input_device *dev) {
    return wlr_input_device_is_libinput(dev) ? wlr_libinput_get_device_handle(dev) : NULL;
}

static bool is_touchpad(struct libinput_device *d) {
    return libinput_device_config_tap_get_finger_count(d) > 0;
}

static void apply_device(const struct spiral_input_config *in, struct wlr_input_device *dev) {
    struct libinput_device *d = libinput_handle(dev);
    if (!d) return;
    bool touchpad = is_touchpad(d);

    if (libinput_device_config_accel_is_available(d)) {
        enum libinput_config_accel_profile profile =
            in->accel_profile == ACCEL_PROFILE_FLAT ? LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT :
            in->accel_profile == ACCEL_PROFILE_ADAPTIVE ? LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE :
            libinput_device_config_accel_get_default_profile(d);
        if (libinput_device_config_accel_get_profiles(d) & profile)
            libinput_device_config_accel_set_profile(d, profile);
        libinput_device_config_accel_set_speed(d, in->sensitivity);
    }
    if (libinput_device_config_scroll_has_natural_scroll(d))
        libinput_device_config_scroll_set_natural_scroll_enabled(
            d, touchpad ? in->touchpad_natural_scroll : in->natural_scroll);
    if (libinput_device_config_left_handed_is_available(d))
        libinput_device_config_left_handed_set(d, in->left_handed);
    if (libinput_device_config_dwt_is_available(d))
        libinput_device_config_dwt_set_enabled(
            d, in->disable_while_typing ? LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
    if (!touchpad) return;

    libinput_device_config_tap_set_enabled(
        d, in->tap_to_click ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
    enum libinput_config_click_method method = in->clickfinger_behavior
        ? LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER
        : libinput_device_config_click_get_default_method(d);
    uint32_t methods = libinput_device_config_click_get_methods(d);
    if (methods && (method == LIBINPUT_CONFIG_CLICK_METHOD_NONE || (methods & method)))
        libinput_device_config_click_set_method(d, method);
}

static void handle_device_destroy(struct wl_listener *listener, void *data) {
    struct spiral_pointer_dev *pd = wl_container_of(listener, pd, destroy);
    wl_list_remove(&pd->destroy.link);
    wl_list_remove(&pd->link);
    free(pd);
}

void spiral_pointer_add_device(struct spiral_server *server, struct wlr_input_device *dev) {
    struct spiral_pointer_dev *pd = calloc(1, sizeof(*pd));
    if (!pd) return;
    pd->dev = dev;
    pd->destroy.notify = handle_device_destroy;
    wl_signal_add(&dev->events.destroy, &pd->destroy);
    wl_list_insert(&server->pointer->devices, &pd->link);
    apply_device(&server->cfg.input, dev);
}

void spiral_pointer_apply_config(struct spiral_server *server) {
    struct spiral_pointer_dev *pd;
    wl_list_for_each(pd, &server->pointer->devices, link) apply_device(&server->cfg.input, pd->dev);
}

double spiral_pointer_scroll_factor(struct spiral_server *server,
                                    const struct wlr_pointer_axis_event *ev) {
    struct libinput_device *d = libinput_handle(&ev->pointer->base);
    bool touchpad = d ? is_touchpad(d) : ev->source == WL_POINTER_AXIS_SOURCE_FINGER;
    return touchpad ? server->cfg.input.touchpad_scroll_factor : server->cfg.input.scroll_factor;
}

/* --- Pointer constraints --- */

struct find_surface {
    struct wlr_surface *surface;
    double *x, *y;
};

static void find_surface_origin(struct wlr_scene_buffer *buffer, int x, int y, void *data) {
    struct find_surface *find = data;
    struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(buffer);
    if (ss && ss->surface == find->surface) {
        *find->x = x;
        *find->y = y;
    }
}

/* Windows can move (output changes), so refresh the origin while it is shown. */
static void update_origin(struct spiral_pointer *p) {
    struct find_surface find = {p->active->surface, &p->origin_x, &p->origin_y};
    wlr_scene_node_for_each_buffer(&p->server->app_tree->node, find_surface_origin, &find);
}

/* The window allowed to hold a constraint, or NULL. */
static struct wlr_surface *constrainable_root(struct spiral_server *server) {
    if (server->locked || !spiral_app_view(server) || server->layer_focus ||
        !server->focused || !server->focused->mapped) return NULL;
    struct wlr_surface *surface = spiral_tl_surface(server->focused);
    return server->seat->keyboard_state.focused_surface == surface ? surface : NULL;
}

static void apply_cursor_hint(struct spiral_pointer *p, struct wlr_pointer_constraint_v1 *c) {
    if (c->type != WLR_POINTER_CONSTRAINT_V1_LOCKED || !c->current.cursor_hint.enabled) return;
    double x = c->current.cursor_hint.x, y = c->current.cursor_hint.y;
    double w = c->surface->current.width, h = c->surface->current.height;
    if (!(x >= 0 && y >= 0 && x < w && y < h)) return;
    wlr_cursor_warp(p->server->cursor, NULL, p->origin_x + x, p->origin_y + y);
    if (p->server->seat->pointer_state.focused_surface == c->surface)
        wlr_seat_pointer_warp(p->server->seat, x, y);
}

static void deactivate(struct spiral_pointer *p) {
    struct wlr_pointer_constraint_v1 *c = p->active;
    if (!c) return;
    p->active = NULL;
    apply_cursor_hint(p, c);
    wlr_pointer_constraint_v1_send_deactivated(c); /* may destroy a oneshot constraint */
}

/* A region update can leave the cursor outside it: move to the nearest point. */
static void keep_inside(struct spiral_pointer *p) {
    struct wlr_cursor *cursor = p->server->cursor;
    double sx = cursor->x - p->origin_x, sy = cursor->y - p->origin_y;
    if (pixman_region32_contains_point(&p->active->region, floor(sx), floor(sy), NULL)) return;
    int n = 0;
    const pixman_box32_t *boxes = pixman_region32_rectangles(&p->active->region, &n);
    double best = -1, bx = sx, by = sy;
    for (int i = 0; i < n; i++) {
        double x = fmin(fmax(sx, boxes[i].x1), boxes[i].x2 - 1);
        double y = fmin(fmax(sy, boxes[i].y1), boxes[i].y2 - 1);
        double dist = (x - sx) * (x - sx) + (y - sy) * (y - sy);
        if (best < 0 || dist < best) {
            best = dist;
            bx = x;
            by = y;
        }
    }
    if (best < 0) return;
    wlr_cursor_warp(cursor, NULL, p->origin_x + bx, p->origin_y + by);
    if (p->server->seat->pointer_state.focused_surface == p->active->surface)
        wlr_seat_pointer_warp(p->server->seat, bx, by);
}

/* Activate or release the constraint to match what has focus now. */
void spiral_pointer_update(struct spiral_server *server) {
    struct spiral_pointer *p = server->pointer;
    if (!p) return;
    struct wlr_surface *root = constrainable_root(server);
    if (p->active) {
        if (root && wlr_surface_get_root_surface(p->active->surface) == root) {
            update_origin(p);
            if (p->active->type == WLR_POINTER_CONSTRAINT_V1_CONFINED) keep_inside(p);
            return;
        }
        deactivate(p);
    }
    if (!root || wl_list_empty(&p->constraints->constraints)) return;

    double sx = 0, sy = 0;
    struct wlr_surface *surface = surface_under_cursor(server, &sx, &sy);
    if (!surface || wlr_surface_get_root_surface(surface) != root) return;
    struct wlr_pointer_constraint_v1 *c =
        wlr_pointer_constraints_v1_constraint_for_surface(p->constraints, surface, server->seat);
    if (!c) return;
    /* The region stays empty until the surface's next commit. A lock does not
     * need it, but confinement has to wait. */
    bool waiting = !pixman_region32_not_empty(&c->region);
    if (waiting ? c->type != WLR_POINTER_CONSTRAINT_V1_LOCKED
                : !pixman_region32_contains_point(&c->region, floor(sx), floor(sy), NULL)) return;
    wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
    p->origin_x = server->cursor->x - sx;
    p->origin_y = server->cursor->y - sy;
    p->active = c;
    wlr_pointer_constraint_v1_send_activated(c);
}

bool spiral_pointer_locked(const struct spiral_server *server) {
    const struct spiral_pointer *p = server->pointer;
    return p && p->active && p->active->type == WLR_POINTER_CONSTRAINT_V1_LOCKED;
}

bool spiral_pointer_motion(struct spiral_server *server, uint32_t time_msec,
                           double *dx, double *dy, double unaccel_dx, double unaccel_dy) {
    struct spiral_pointer *p = server->pointer;
    if (server->locked) return true;
    wlr_relative_pointer_manager_v1_send_relative_motion(
        p->relative, server->seat, (uint64_t)time_msec * 1000, *dx, *dy, unaccel_dx, unaccel_dy);
    if (!p->active) return true;
    if (p->active->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) return false;

    update_origin(p);
    double sx = server->cursor->x - p->origin_x, sy = server->cursor->y - p->origin_y;
    double nx = sx, ny = sy;
    if (!wlr_region_confine(&p->active->region, sx, sy, sx + *dx, sy + *dy, &nx, &ny)) {
        nx = sx;
        ny = sy;
    }
    *dx = nx - sx;
    *dy = ny - sy;
    return true;
}

static void handle_set_region(struct wl_listener *listener, void *data) {
    struct spiral_constraint *sc = wl_container_of(listener, sc, set_region);
    spiral_pointer_update(sc->server);
}

static void handle_constraint_destroy(struct wl_listener *listener, void *data) {
    struct spiral_constraint *sc = wl_container_of(listener, sc, destroy);
    struct spiral_pointer *p = sc->server->pointer;
    if (p->active == sc->wlr) { /* the client unlocked */
        p->active = NULL;
        apply_cursor_hint(p, sc->wlr);
    }
    wl_list_remove(&sc->set_region.link);
    wl_list_remove(&sc->destroy.link);
    free(sc);
}

static void handle_new_constraint(struct wl_listener *listener, void *data) {
    struct spiral_pointer *p = wl_container_of(listener, p, new_constraint);
    struct wlr_pointer_constraint_v1 *c = data;
    struct spiral_constraint *sc = calloc(1, sizeof(*sc));
    if (!sc) return;
    sc->server = p->server;
    sc->wlr = c;
    sc->set_region.notify = handle_set_region;
    wl_signal_add(&c->events.set_region, &sc->set_region);
    sc->destroy.notify = handle_constraint_destroy;
    wl_signal_add(&c->events.destroy, &sc->destroy);
    spiral_pointer_update(p->server);
}

static void handle_keyboard_focus(struct wl_listener *listener, void *data) {
    struct spiral_pointer *p = wl_container_of(listener, p, keyboard_focus);
    spiral_pointer_update(p->server);
}

void spiral_pointer_init(struct spiral_server *server) {
    struct spiral_pointer *p = calloc(1, sizeof(*p));
    if (!p) abort();
    p->server = server;
    wl_list_init(&p->devices);
    p->constraints = wlr_pointer_constraints_v1_create(server->wl_display);
    p->relative = wlr_relative_pointer_manager_v1_create(server->wl_display);
    if (!p->constraints || !p->relative) abort();
    p->new_constraint.notify = handle_new_constraint;
    wl_signal_add(&p->constraints->events.new_constraint, &p->new_constraint);
    p->keyboard_focus.notify = handle_keyboard_focus;
    wl_signal_add(&server->seat->keyboard_state.events.focus_change, &p->keyboard_focus);
    server->pointer = p;
}

void spiral_pointer_finish(struct spiral_server *server) {
    struct spiral_pointer *p = server->pointer;
    if (!p) return;
    struct spiral_pointer_dev *pd, *tmp;
    wl_list_for_each_safe(pd, tmp, &p->devices, link) handle_device_destroy(&pd->destroy, NULL);
    wl_list_remove(&p->new_constraint.link);
    wl_list_remove(&p->keyboard_focus.link);
    server->pointer = NULL;
    free(p);
}
