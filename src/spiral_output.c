#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include "spiral_internal.h"

#include <stdlib.h>

/* The oldest output: it sits at the layout origin and carries Spiral's UI. */
struct spiral_output *spiral_primary_output(struct spiral_server *server) {
    if (wl_list_empty(&server->outputs)) return NULL;
    return wl_container_of(server->outputs.next, (struct spiral_output *)NULL, link);
}

static void handle_output_frame(struct wl_listener *listener, void *data) {
    struct spiral_output *out = wl_container_of(listener, out, frame);
    struct spiral_server *server = out->server;
    (void)data;
    if (!out->wlr_output->enabled) return;

    spiral_render_buffers_if_dirty(server);
    wlr_scene_output_commit(out->scene_output, NULL);

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(out->scene_output, &now);
}

/* Auto scale from the panel's pixel density; unknown sizes stay at 1. */
static double output_scale(const struct spiral_server *server, struct wlr_output *output) {
    if (server->cfg.scale > 0.0) return server->cfg.scale;
    if (output->phys_width <= 0 || !output->current_mode) return 1.0;
    double dpi = output->current_mode->width / (output->phys_width / 25.4);
    return dpi >= 192.0 ? 2.0 : dpi >= 144.0 ? 1.5 : 1.0;
}

/* Sizes, positions and scale follow the output layout. */
static void outputs_changed(struct spiral_server *server) {
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) {
        wlr_output_effective_resolution(out->wlr_output, &out->width, &out->height);
    }
    spiral_arrange_outputs(server);
    spiral_lock_geometry(server);
    spiral_toast_hide(server);
    server->switcher.dirty = true;
    server->home_dirty = true;
    server->settings_dirty = server->settings_visible;
    server->app_dirty = server->app_visible;
    spiral_redraw(server);
}

static void handle_layout_change(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, layout_change);
    outputs_changed(server);
}

void spiral_apply_output_scales(struct spiral_server *server) {
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) {
        double scale = output_scale(server, out->wlr_output);
        if (scale == (double)out->wlr_output->scale) continue;
        struct wlr_output_state state;
        wlr_output_state_init(&state);
        wlr_output_state_set_scale(&state, scale);
        wlr_output_commit_state(out->wlr_output, &state);
        wlr_output_state_finish(&state);
    }
}

static void handle_output_request_state(struct wl_listener *listener, void *data) {
    struct spiral_output *out = wl_container_of(listener, out, request_state);
    struct wlr_output_event_request_state *ev = data;
    wlr_output_commit_state(out->wlr_output, ev->state);
}

static void handle_output_destroy(struct wl_listener *listener, void *data) {
    struct spiral_output *out = wl_container_of(listener, out, destroy);
    (void)data;
    struct spiral_server *server = out->server;
    struct wlr_output *wlr_output = out->wlr_output;
    wl_list_remove(&out->frame.link);
    wl_list_remove(&out->request_state.link);
    wl_list_remove(&out->destroy.link);
    wl_list_remove(&out->link);
    free(out);
    spiral_layers_output_destroyed(server, wlr_output);
    /* Unplugging while the screens are off must not leave the rest dark. */
    struct spiral_output *other;
    wl_list_for_each(other, &server->outputs, link) {
        if (other->powered_off) {
            spiral_power_activity(server);
            break;
        }
    }
}

static void handle_new_output(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, new_output);
    struct wlr_output *wlr_output = data;

    wlr_output_init_render(wlr_output, server->allocator, server->renderer);

    struct wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, true);
    struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
    if (mode) {
        wlr_output_state_set_mode(&state, mode);
    }
    wlr_output_commit_state(wlr_output, &state);
    wlr_output_state_finish(&state);

    struct spiral_output *out = calloc(1, sizeof(*out));
    out->server = server;
    out->wlr_output = wlr_output;
    wlr_output_effective_resolution(wlr_output, &out->width, &out->height);
    if (out->width <= 0) out->width = 1280;
    if (out->height <= 0) out->height = 800;

    out->frame.notify = handle_output_frame;
    wl_signal_add(&wlr_output->events.frame, &out->frame);
    out->request_state.notify = handle_output_request_state;
    wl_signal_add(&wlr_output->events.request_state, &out->request_state);
    out->destroy.notify = handle_output_destroy;
    wl_signal_add(&wlr_output->events.destroy, &out->destroy);

    wl_list_insert(server->outputs.prev, &out->link);

    struct wlr_output_layout_output *lout = wlr_output_layout_add_auto(server->output_layout, wlr_output);
    out->scene_output = wlr_scene_output_create(server->scene, wlr_output);
    wlr_scene_output_layout_add_output(server->scene_layout, lout, out->scene_output);

    spiral_apply_output_scales(server); /* mode is now current, so density is known */
    outputs_changed(server);
    spiral_power_activity(server);
}

void spiral_output_init(struct spiral_server *server) {
    server->output_layout = wlr_output_layout_create(server->wl_display);
    wl_list_init(&server->outputs);
    server->new_output.notify = handle_new_output;
    wl_signal_add(&server->backend->events.new_output, &server->new_output);

    server->layout_change.notify = handle_layout_change;
    wl_signal_add(&server->output_layout->events.change, &server->layout_change);
    wlr_xdg_output_manager_v1_create(server->wl_display, server->output_layout);
    wlr_viewporter_create(server->wl_display);
    wlr_fractional_scale_manager_v1_create(server->wl_display, 1);
}

void spiral_output_finish(struct spiral_server *server) {
    if (server->output_layout) {
        wl_list_remove(&server->new_output.link);
        wl_list_remove(&server->layout_change.link);
    }
}
