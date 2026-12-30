#include "client.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* Events nobody checks still need a handler, or libwayland aborts. */
static void ignore(void) {}

static void attach(struct surface *s, int w, int h) {
    if (w <= 0) w = 64;
    if (h <= 0) h = 64;
    if (s->buffer && (s->buf_w != w || s->buf_h != h)) {
        wl_buffer_destroy(s->buffer);
        s->buffer = NULL;
    }
    if (!s->buffer) {
        int stride = w * 4, size = stride * h;
        int fd = memfd_create("test-buffer", MFD_CLOEXEC);
        assert(fd >= 0 && ftruncate(fd, size) == 0);
        struct wl_shm_pool *pool = wl_shm_create_pool(s->client->shm, fd, size);
        s->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
        wl_shm_pool_destroy(pool);
        close(fd);
        s->buf_w = w;
        s->buf_h = h;
    }
    wl_surface_attach(s->wl, s->buffer, 0, 0);
    wl_surface_damage_buffer(s->wl, 0, 0, w, h);
    wl_surface_commit(s->wl);
}

/* xdg-shell */

static void xdg_configure(void *data, struct xdg_surface *xdg, uint32_t serial) {
    struct surface *s = data;
    xdg_surface_ack_configure(xdg, serial);
    s->configures++;
    attach(s, s->w, s->h);
}
static const struct xdg_surface_listener xdg_listener = { .configure = xdg_configure };

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h,
                               struct wl_array *states) {
    struct surface *s = data;
    s->w = w;
    s->h = h;
    s->fullscreen = s->activated = false;
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN) s->fullscreen = true;
        if (*state == XDG_TOPLEVEL_STATE_ACTIVATED) s->activated = true;
    }
}
static void toplevel_close(void *data, struct xdg_toplevel *t) {
    ((struct surface *)data)->close_requested = true;
}
static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
    .configure_bounds = (void *)ignore,
    .wm_capabilities = (void *)ignore,
};

static void popup_configure(void *data, struct xdg_popup *p, int32_t x, int32_t y,
                            int32_t w, int32_t h) {
    struct surface *s = data;
    s->x = x;
    s->y = y;
    s->w = w;
    s->h = h;
}
static void popup_done(void *data, struct xdg_popup *p) {
    ((struct surface *)data)->popup_done = true;
}
static const struct xdg_popup_listener popup_listener = {
    .configure = popup_configure,
    .popup_done = popup_done,
    .repositioned = (void *)ignore,
};

/* layer-shell */

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
                            uint32_t w, uint32_t h) {
    struct surface *s = data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    s->configures++;
    s->w = (int)w;
    s->h = (int)h;
    attach(s, s->w, s->h);
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    ((struct surface *)data)->closed = true;
}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

/* Keyboard and pointer */

static void kb_keymap(void *data, struct wl_keyboard *kb, uint32_t format, int32_t fd,
                      uint32_t size) {
    close(fd);
}
static void kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface, struct wl_array *keys) {
    struct client *c = data;
    c->kb_focus = surface;
    c->kb_enters++;
}
static void kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface) {
    struct client *c = data;
    c->kb_focus = NULL;
    c->kb_leaves++;
}
static void kb_key(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t time,
                   uint32_t key, uint32_t state) {
    struct client *c = data;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
    c->keys++;
    c->last_key = key;
}
static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = kb_keymap,
    .enter = kb_enter,
    .leave = kb_leave,
    .key = kb_key,
    .modifiers = (void *)ignore,
    .repeat_info = (void *)ignore,
};

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y) {
    struct client *c = data;
    c->ptr_focus = surface;
    c->ptr_x = wl_fixed_to_double(x);
    c->ptr_y = wl_fixed_to_double(y);
    c->ptr_enters++;
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *surface) {
    ((struct client *)data)->ptr_focus = NULL;
}
static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x,
                       wl_fixed_t y) {
    struct client *c = data;
    c->ptr_x = wl_fixed_to_double(x);
    c->ptr_y = wl_fixed_to_double(y);
    c->ptr_motions++;
}
static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time,
                       uint32_t button, uint32_t state) {
    struct client *c = data;
    c->buttons++;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) c->button_serial = serial;
}
static const struct wl_pointer_listener pointer_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = (void *)ignore,
    .frame = (void *)ignore,
    .axis_source = (void *)ignore,
    .axis_stop = (void *)ignore,
    .axis_discrete = (void *)ignore,
};

/* Drag and drop */

static void offer_offer(void *data, struct wl_data_offer *offer, const char *mime) {
    if (strcmp(mime, TEST_MIME) == 0) ((struct client *)data)->offer_has_mime = true;
}
static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_offer,
    .source_actions = (void *)ignore,
    .action = (void *)ignore,
};

static void dd_data_offer(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    struct client *c = data;
    c->offer_has_mime = false;
    wl_data_offer_add_listener(offer, &offer_listener, c);
}
static void drop_offer(struct client *c) {
    if (c->offer) wl_data_offer_destroy(c->offer);
    c->offer = NULL;
}
static void dd_enter(void *data, struct wl_data_device *dd, uint32_t serial,
                     struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
                     struct wl_data_offer *offer) {
    struct client *c = data;
    drop_offer(c);
    c->offer = offer;
    c->dropped = false;
    c->drag_over = surface;
    c->drag_enters++;
    if (offer) {
        wl_data_offer_accept(offer, serial, TEST_MIME);
        wl_data_offer_set_actions(offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
                                  WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    }
}
static void dd_leave(void *data, struct wl_data_device *dd) {
    struct client *c = data;
    c->drag_over = NULL;
    c->drag_leaves++;
    /* wlroots sends leave after drop too; the data is still to be read. */
    if (!c->dropped) drop_offer(c);
}
static void dd_drop(void *data, struct wl_data_device *dd) {
    struct client *c = data;
    c->drops++;
    c->dropped = true;
}
/* Clipboard offers are not under test; free them. */
static void dd_selection(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    if (offer) wl_data_offer_destroy(offer);
}
static const struct wl_data_device_listener data_device_listener = {
    .data_offer = dd_data_offer,
    .enter = dd_enter,
    .leave = dd_leave,
    .motion = (void *)ignore,
    .drop = dd_drop,
    .selection = dd_selection,
};

static void source_send(void *data, struct wl_data_source *s, const char *mime, int32_t fd) {
    struct client *c = data;
    c->source_sent = write(fd, "dragged", 7) == 7;
    close(fd);
}
static void source_cancelled(void *data, struct wl_data_source *s) {
    ((struct client *)data)->source_cancelled = true;
}
static void source_dropped(void *data, struct wl_data_source *s) {
    ((struct client *)data)->source_dropped = true;
}
static void source_finished(void *data, struct wl_data_source *s) {
    ((struct client *)data)->source_finished = true;
}
static const struct wl_data_source_listener source_listener = {
    .target = (void *)ignore,
    .send = source_send,
    .cancelled = source_cancelled,
    .dnd_drop_performed = source_dropped,
    .dnd_finished = source_finished,
    .action = (void *)ignore,
};

/* Registry */

static void wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = { .ping = wm_ping };

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    struct client *c = data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !c->keyboard) {
        c->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(c->keyboard, &keyboard_listener, c);
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !c->pointer) {
        c->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(c->pointer, &pointer_listener, c);
    }
}
static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = (void *)ignore,
};

static void global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                   uint32_t version) {
    struct client *c = data;
#define BIND(field, type, v) \
    if (strcmp(iface, type##_interface.name) == 0) \
        c->field = wl_registry_bind(reg, name, &type##_interface, v)
    BIND(compositor, wl_compositor, 4);
    BIND(shm, wl_shm, 1);
    BIND(seat, wl_seat, 5);
    BIND(wm_base, xdg_wm_base, 3);
    BIND(layer_shell, zwlr_layer_shell_v1, 4);
    BIND(activation, xdg_activation_v1, 1);
    BIND(ddm, wl_data_device_manager, 3);
#undef BIND
    if (strcmp(iface, wl_seat_interface.name) == 0)
        wl_seat_add_listener(c->seat, &seat_listener, c);
    if (strcmp(iface, xdg_wm_base_interface.name) == 0)
        xdg_wm_base_add_listener(c->wm_base, &wm_listener, c);
}
static const struct wl_registry_listener registry_listener = {
    .global = global,
    .global_remove = (void *)ignore,
};

struct client *client_connect(const char *socket) {
    struct client *c = calloc(1, sizeof(*c));
    c->display = wl_display_connect(socket);
    if (!c->display) {
        free(c);
        return NULL;
    }
    c->registry = wl_display_get_registry(c->display);
    wl_registry_add_listener(c->registry, &registry_listener, c);
    return c;
}

bool client_ready(const struct client *c) {
    return c->compositor && c->shm && c->seat && c->keyboard && c->pointer && c->wm_base &&
           c->layer_shell && c->activation && c->ddm;
}

/* Frees the proxies without flushing, so the server only sees the connection
 * close, as when a client crashes. */
void client_disconnect(struct client *c) {
    while (c->nsurfaces) surface_destroy(c->surfaces[c->nsurfaces - 1]);
    drop_offer(c);
    if (c->source) wl_data_source_destroy(c->source);
    if (c->data_device) wl_data_device_destroy(c->data_device);
    if (c->keyboard) wl_keyboard_destroy(c->keyboard);
    if (c->pointer) wl_pointer_destroy(c->pointer);
    if (c->seat) wl_seat_destroy(c->seat);
    if (c->ddm) wl_data_device_manager_destroy(c->ddm);
    if (c->activation) xdg_activation_v1_destroy(c->activation);
    if (c->layer_shell) zwlr_layer_shell_v1_destroy(c->layer_shell);
    if (c->wm_base) xdg_wm_base_destroy(c->wm_base);
    if (c->shm) wl_shm_destroy(c->shm);
    if (c->compositor) wl_compositor_destroy(c->compositor);
    wl_registry_destroy(c->registry);
    wl_display_disconnect(c->display);
    free(c);
}

/* Surfaces */

static struct surface *new_surface(struct client *c) {
    struct surface *s = calloc(1, sizeof(*s));
    s->client = c;
    s->wl = wl_compositor_create_surface(c->compositor);
    assert(c->nsurfaces < 16);
    c->surfaces[c->nsurfaces++] = s;
    if (!c->data_device) {
        c->data_device = wl_data_device_manager_get_data_device(c->ddm, c->seat);
        wl_data_device_add_listener(c->data_device, &data_device_listener, c);
    }
    return s;
}

struct surface *client_toplevel(struct client *c, const char *app_id) {
    struct surface *s = new_surface(c);
    s->xdg = xdg_wm_base_get_xdg_surface(c->wm_base, s->wl);
    xdg_surface_add_listener(s->xdg, &xdg_listener, s);
    s->toplevel = xdg_surface_get_toplevel(s->xdg);
    xdg_toplevel_add_listener(s->toplevel, &toplevel_listener, s);
    xdg_toplevel_set_app_id(s->toplevel, app_id);
    wl_surface_commit(s->wl);
    return s;
}

struct surface *client_popup(struct surface *parent, int anchor_x, int anchor_y,
                             int w, int h, uint32_t adjust) {
    struct client *c = parent->client;
    struct surface *s = new_surface(c);
    s->xdg = xdg_wm_base_get_xdg_surface(c->wm_base, s->wl);
    xdg_surface_add_listener(s->xdg, &xdg_listener, s);
    s->positioner = xdg_wm_base_create_positioner(c->wm_base);
    xdg_positioner_set_size(s->positioner, w, h);
    xdg_positioner_set_anchor_rect(s->positioner, anchor_x, anchor_y, 1, 1);
    xdg_positioner_set_anchor(s->positioner, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
    xdg_positioner_set_gravity(s->positioner, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(s->positioner, adjust);
    s->popup = xdg_surface_get_popup(s->xdg, parent->xdg, s->positioner);
    xdg_popup_add_listener(s->popup, &popup_listener, s);
    wl_surface_commit(s->wl);
    return s;
}

struct surface *client_layer(struct client *c, uint32_t anchor, int w, int h,
                             int exclusive, uint32_t keyboard) {
    struct surface *s = new_surface(c);
    s->layer = zwlr_layer_shell_v1_get_layer_surface(c->layer_shell, s->wl, NULL,
                                                     ZWLR_LAYER_SHELL_V1_LAYER_TOP, "test");
    zwlr_layer_surface_v1_add_listener(s->layer, &layer_listener, s);
    zwlr_layer_surface_v1_set_anchor(s->layer, anchor);
    zwlr_layer_surface_v1_set_size(s->layer, w, h);
    zwlr_layer_surface_v1_set_exclusive_zone(s->layer, exclusive);
    zwlr_layer_surface_v1_set_keyboard_interactivity(s->layer, keyboard);
    wl_surface_commit(s->wl);
    return s;
}

void surface_unmap(struct surface *s) {
    wl_surface_attach(s->wl, NULL, 0, 0);
    wl_surface_commit(s->wl);
}

void surface_destroy(struct surface *s) {
    if (s->popup) xdg_popup_destroy(s->popup);
    if (s->positioner) xdg_positioner_destroy(s->positioner);
    if (s->toplevel) xdg_toplevel_destroy(s->toplevel);
    if (s->xdg) xdg_surface_destroy(s->xdg);
    if (s->layer) zwlr_layer_surface_v1_destroy(s->layer);
    if (s->buffer) wl_buffer_destroy(s->buffer);
    wl_surface_destroy(s->wl);
    struct client *c = s->client;
    for (int i = 0; i < c->nsurfaces; i++) {
        if (c->surfaces[i] != s) continue;
        memmove(&c->surfaces[i], &c->surfaces[i + 1],
                (--c->nsurfaces - i) * sizeof(*c->surfaces));
        break;
    }
    free(s);
}

void client_start_drag(struct client *c, struct surface *origin, uint32_t serial) {
    c->source_cancelled = c->source_dropped = c->source_finished = c->source_sent = false;
    c->source = wl_data_device_manager_create_data_source(c->ddm);
    wl_data_source_add_listener(c->source, &source_listener, c);
    wl_data_source_offer(c->source, TEST_MIME);
    wl_data_source_set_actions(c->source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    wl_data_device_start_drag(c->data_device, c->source, origin->wl, NULL, serial);
}

void client_source_destroy(struct client *c) {
    wl_data_source_destroy(c->source);
    c->source = NULL;
}

static void token_done(void *data, struct xdg_activation_token_v1 *t, const char *token) {
    struct client *c = data;
    snprintf(c->token, sizeof(c->token), "%s", token);
    xdg_activation_token_v1_destroy(t);
}
static const struct xdg_activation_token_v1_listener token_listener = { .done = token_done };

void client_request_token(struct client *c) {
    c->token[0] = '\0';
    struct xdg_activation_token_v1 *t = xdg_activation_v1_get_activation_token(c->activation);
    xdg_activation_token_v1_add_listener(t, &token_listener, c);
    xdg_activation_token_v1_commit(t);
}
