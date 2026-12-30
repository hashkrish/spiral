#include <wlr/interfaces/wlr_output.h>
#include <wlr/util/log.h>
#include <wlr/xwayland.h>
#include "spiral_capture.h"
#include "spiral_gpu.h"

static struct wlr_compositor *gpu_compositor;
static struct wl_listener renderer_lost;
static struct wl_event_source *recover_idle;
static struct spiral_server *gpu_server;
static struct wl_event_source *restore_timer;

static void drop_buffer_node(struct wlr_scene_buffer **node) {
    if (*node) wlr_scene_node_destroy(&(*node)->node);
    *node = NULL;
}

static int restore_sizes(void *data) {
    spiral_arrange_outputs(data);
    return 0;
}

/* Windows lose their textures with the renderer and an idle one would stay
 * blank. A resize makes it draw again; the real size returns shortly after. */
static void make_windows_redraw(struct spiral_server *server) {
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        if (!tl->mapped) continue;
        struct wlr_xwayland_surface *xs = tl->xsurface;
        if (!xs) {
            int w = tl->xdg_toplevel->current.width, h = tl->xdg_toplevel->current.height;
            if (w > 0 && h > 1) wlr_xdg_toplevel_set_size(tl->xdg_toplevel, w, h - 1);
        } else if (!xs->parent && xs->height > 1) {
            wlr_xwayland_surface_configure(xs, xs->x, xs->y, xs->width, xs->height - 1);
        }
    }
    if (!restore_timer)
        restore_timer = wl_event_loop_add_timer(server->event_loop, restore_sizes, server);
    if (restore_timer) wl_event_source_timer_update(restore_timer, 200);
}

/* Same order as sway: switch everything to the new pair, then destroy the old. */
static void recover(void *data) {
    struct spiral_server *server = data;
    recover_idle = NULL;
    wlr_log(WLR_INFO, "Re-creating the renderer after a GPU reset");

    struct wlr_renderer *renderer = wlr_renderer_autocreate(server->backend);
    struct wlr_allocator *allocator =
        renderer ? wlr_allocator_autocreate(server->backend, renderer) : NULL;
    if (!allocator) {
        wlr_log(WLR_ERROR, "Could not re-create the renderer");
        if (renderer) wlr_renderer_destroy(renderer);
        return;
    }
    struct wlr_renderer *old_renderer = server->renderer;
    struct wlr_allocator *old_allocator = server->allocator;
    server->renderer = renderer;
    server->allocator = allocator;
    wl_list_remove(&renderer_lost.link);
    wl_signal_add(&renderer->events.lost, &renderer_lost);

    /* These hold the old renderer, allocator or textures made with it. */
    spiral_capture_drop_windows(server);
    wlr_cursor_unset_image(server->cursor);
    drop_buffer_node(&server->home_buffer_node);
    drop_buffer_node(&server->settings_buffer_node);
    drop_buffer_node(&server->app_buffer_node);
    drop_buffer_node(&server->lock_buffer_node);
    drop_buffer_node(&server->switcher.node);
    spiral_toast_hide(server);
    drop_buffer_node(&server->toast_node);

    /* The wl_shm and dmabuf globals stay: initialising them again would duplicate them. */
    wlr_compositor_set_renderer(gpu_compositor, renderer);
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) {
        if (!wlr_output_init_render(out->wlr_output, allocator, renderer))
            wlr_log(WLR_ERROR, "Could not reinitialise output %s", out->wlr_output->name);
    }
    wlr_allocator_destroy(old_allocator);
    wlr_renderer_destroy(old_renderer);

    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    make_windows_redraw(server);
    server->home_dirty = server->settings_dirty = server->app_dirty = true;
    server->lock_dirty = server->locked;
    spiral_redraw(server);
    wl_list_for_each(out, &server->outputs, link) {
        wlr_output_update_needs_frame(out->wlr_output);
        wlr_output_schedule_frame(out->wlr_output);
    }
}

/* The signal comes from inside a render call, so rebuild once that has returned. */
static void handle_renderer_lost(struct wl_listener *listener, void *data) {
    (void)listener;
    (void)data;
    if (!recover_idle)
        recover_idle = wl_event_loop_add_idle(gpu_server->event_loop, recover, gpu_server);
}

void spiral_gpu_init(struct spiral_server *server, struct wlr_compositor *compositor) {
    gpu_server = server;
    gpu_compositor = compositor;
    renderer_lost.notify = handle_renderer_lost;
    wl_signal_add(&server->renderer->events.lost, &renderer_lost);
}

void spiral_gpu_finish(struct spiral_server *server) {
    (void)server;
    if (recover_idle) wl_event_source_remove(recover_idle);
    recover_idle = NULL;
    if (restore_timer) wl_event_source_remove(restore_timer);
    restore_timer = NULL;
    if (gpu_compositor) wl_list_remove(&renderer_lost.link);
    gpu_compositor = NULL;
}
