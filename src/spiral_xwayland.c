#define _GNU_SOURCE
#include "spiral_compositor.h"
#include "spiral_capture.h"

#include <stdlib.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/util/log.h>
#include <wlr/xcursor.h>
#include <wlr/xwayland.h>

/* Menus, tooltips and the like position themselves; they are not windows. */
static bool is_popup(const struct spiral_toplevel *tl) {
    return tl->xsurface->override_redirect;
}

static void handle_map(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, map);
    struct spiral_server *server = tl->server;
    struct wlr_xwayland_surface *xs = tl->xsurface;

    tl->scene_tree = wlr_scene_tree_create(is_popup(tl) ? server->x_popup_tree : server->app_tree);
    if (!tl->scene_tree) return;
    wlr_scene_subsurface_tree_create(tl->scene_tree, xs->surface);

    if (is_popup(tl)) {
        wlr_scene_node_set_position(&tl->scene_tree->node, xs->x, xs->y);
        if (spiral_app_view(server) && !server->layer_focus &&
            wlr_xwayland_surface_override_redirect_wants_focus(xs))
            spiral_keyboard_enter(server, xs->surface);
        return;
    }

    tl->mapped = true;
    tl->seq = ++server->window_serial;
    wl_list_insert(&server->toplevels, &tl->link);
    spiral_switcher_windows_changed(server, NULL);
    spiral_fit_toplevel(server, tl);
    spiral_capture_window_mapped(tl);
    if (!spiral_grant_focus(server, tl, xs->pid)) spiral_update_visibility(server);
}

static void handle_unmap(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, unmap);
    struct spiral_server *server = tl->server;
    bool was_window = tl->mapped;

    tl->mapped = false;
    spiral_capture_window_unmapped(tl);
    wl_list_remove(&tl->link);
    wl_list_init(&tl->link);
    if (tl->scene_tree) {
        wlr_scene_node_destroy(&tl->scene_tree->node);
        tl->scene_tree = NULL;
    }
    if (was_window) spiral_toplevel_unmapped(server, tl);
    else spiral_restore_keyboard_focus(server);
}

static void handle_associate(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, associate);
    tl->map.notify = handle_map;
    wl_signal_add(&tl->xsurface->surface->events.map, &tl->map);
    tl->unmap.notify = handle_unmap;
    wl_signal_add(&tl->xsurface->surface->events.unmap, &tl->unmap);
}

static void handle_dissociate(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, dissociate);
    wl_list_remove(&tl->map.link);
    wl_list_remove(&tl->unmap.link);
}

static void handle_request_configure(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, request_configure);
    struct wlr_xwayland_surface_configure_event *ev = data;
    /* Managed windows keep our geometry; everything else gets what it asks. */
    if (tl->mapped && !tl->xsurface->parent) spiral_fit_toplevel(tl->server, tl);
    else wlr_xwayland_surface_configure(tl->xsurface, ev->x, ev->y, ev->width, ev->height);
}

static void handle_set_geometry(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, set_geometry);
    if (tl->scene_tree && is_popup(tl))
        wlr_scene_node_set_position(&tl->scene_tree->node, tl->xsurface->x, tl->xsurface->y);
}

static void handle_request_fullscreen(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, request_fullscreen);
    if (tl->mapped) spiral_fit_toplevel(tl->server, tl);
}

static void handle_request_activate(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, request_activate);
    if (tl->mapped) spiral_grant_focus(tl->server, tl, tl->xsurface->pid);
}

static void handle_set_title(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, set_title);
    spiral_capture_window_meta(tl);
    if (tl->server->switcher.visible) spiral_redraw(tl->server);
}

static void handle_set_class(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, set_app_id);
    spiral_capture_window_meta(tl);
    tl->meta_done = false;
    if (tl->server->switcher.visible) spiral_redraw(tl->server);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, destroy);
    spiral_capture_window_unmapped(tl);
    wl_list_remove(&tl->associate.link);
    wl_list_remove(&tl->set_title.link);
    wl_list_remove(&tl->set_app_id.link);
    wl_list_remove(&tl->dissociate.link);
    wl_list_remove(&tl->destroy.link);
    wl_list_remove(&tl->request_configure.link);
    wl_list_remove(&tl->request_fullscreen.link);
    wl_list_remove(&tl->request_activate.link);
    wl_list_remove(&tl->set_geometry.link);
    wl_list_remove(&tl->link);
    free(tl);
}

static void handle_new_surface(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, new_xwayland_surface);
    struct wlr_xwayland_surface *xs = data;
    struct spiral_toplevel *tl = calloc(1, sizeof(*tl));
    if (!tl) return;
    tl->server = server;
    tl->xsurface = xs;
    tl->widget_idx = -1;
    wl_list_init(&tl->link);

#define LISTEN(field, handler, signal) \
    tl->field.notify = handler; wl_signal_add(&xs->events.signal, &tl->field)
    LISTEN(associate, handle_associate, associate);
    LISTEN(dissociate, handle_dissociate, dissociate);
    LISTEN(destroy, handle_destroy, destroy);
    LISTEN(request_configure, handle_request_configure, request_configure);
    LISTEN(request_fullscreen, handle_request_fullscreen, request_fullscreen);
    LISTEN(request_activate, handle_request_activate, request_activate);
    LISTEN(set_geometry, handle_set_geometry, set_geometry);
    LISTEN(set_title, handle_set_title, set_title);
    LISTEN(set_app_id, handle_set_class, set_class);
#undef LISTEN
}

static void handle_ready(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, xwayland_ready);
    wlr_xwayland_set_seat(server->xwayland, server->seat);
    struct wlr_xcursor *cursor = wlr_xcursor_manager_get_xcursor(server->cursor_mgr, "default", 1.0f);
    if (cursor && cursor->image_count) {
        struct wlr_xcursor_image *img = cursor->images[0];
        wlr_xwayland_set_cursor(server->xwayland, wlr_xcursor_image_get_buffer(img),
                                img->hotspot_x, img->hotspot_y);
    }
}

void spiral_xwayland_init(struct spiral_server *server, struct wlr_compositor *compositor) {
    /* Lazy: the X server only starts when an X11 client first connects. */
    server->xwayland = wlr_xwayland_create(server->wl_display, compositor, true);
    if (!server->xwayland) {
        wlr_log(WLR_ERROR, "XWayland unavailable; X11 applications will not run");
        unsetenv("DISPLAY");
        return;
    }
    server->xwayland_ready.notify = handle_ready;
    wl_signal_add(&server->xwayland->events.ready, &server->xwayland_ready);
    server->new_xwayland_surface.notify = handle_new_surface;
    wl_signal_add(&server->xwayland->events.new_surface, &server->new_xwayland_surface);
    setenv("DISPLAY", server->xwayland->display_name, 1);
}

void spiral_xwayland_finish(struct spiral_server *server) {
    if (!server->xwayland) return;
    wl_list_remove(&server->xwayland_ready.link);
    wl_list_remove(&server->new_xwayland_surface.link);
    wlr_xwayland_destroy(server->xwayland);
    server->xwayland = NULL;
}
