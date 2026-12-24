#define _GNU_SOURCE
#include "spiral_compositor.h"
#include "spiral_render.h"

#include <stdio.h>

#define TOAST_SIDE 200
#define TOAST_MARGIN 16
#define TOAST_MS 6000

void spiral_toast_hide(struct spiral_server *server) {
    server->toast_id = 0;
    if (server->toast_node) wlr_scene_node_set_enabled(&server->toast_node->node, false);
}

static int handle_timeout(void *data) {
    spiral_toast_hide(data);
    return 0;
}

static void show(struct spiral_server *server, const struct spiral_notification *n) {
    struct spiral_output *out = spiral_primary_output(server);
    if (!out) return;
    struct spiral_tile_spec tile = {0};
    tile.icon = DS_ICON_BELL;
    tile.meter = -1.0;
    tile.is_alert = n->critical;
    tile.title_scale = 0.085;
    snprintf(tile.title, sizeof(tile.title), "%.63s", n->summary);
    snprintf(tile.subline, sizeof(tile.subline), "%s", n->app[0] ? n->app : "Notification");
    snprintf(tile.accent_hex, sizeof(tile.accent_hex), "#ffd76e");
    snprintf(tile.preview_text, sizeof(tile.preview_text), "%s", n->body);

    struct wlr_buffer *buf = spiral_render_toast(TOAST_SIDE, &server->cfg, &tile);
    int x = out->usable.x + out->usable.width - TOAST_SIDE - TOAST_MARGIN;
    spiral_set_scene_buffer(server, &server->toast_node, server->toast_tree, buf,
                            x, out->usable.y + TOAST_MARGIN, TOAST_SIDE, TOAST_SIDE);
    if (!server->toast_node) return;
    wlr_scene_node_set_enabled(&server->toast_node->node, true);
    server->toast_id = n->id;

    if (!server->toast_timer)
        server->toast_timer = wl_event_loop_add_timer(server->event_loop, handle_timeout, server);
    /* Critical notifications stay until dismissed. */
    if (server->toast_timer)
        wl_event_source_timer_update(server->toast_timer, n->critical ? 0 : TOAST_MS);
}

void spiral_toast_message(struct spiral_server *server, const char *title,
                          const char *body, bool alert) {
    /* The id matches nothing in the store, so clicking only dismisses it. */
    struct spiral_notification n = {.id = UINT32_MAX, .app = "Spiral", .critical = alert};
    spiral_notify_copy(n.summary, sizeof(n.summary), title);
    spiral_notify_copy(n.body, sizeof(n.body), body);
    show(server, &n);
    if (alert && server->toast_timer) wl_event_source_timer_update(server->toast_timer, TOAST_MS);
    spiral_redraw(server);
}

/* Call after any change to the store; new_id is the notification just posted. */
void spiral_notifications_changed(struct spiral_server *server, uint32_t new_id) {
    struct spiral_notification *n = new_id ? spiral_notify_find(&server->notify, new_id) : NULL;
    if (n && !server->locked && (!server->notify.do_not_disturb || n->critical))
        show(server, n);
    else if (server->toast_id && !spiral_notify_find(&server->notify, server->toast_id))
        spiral_toast_hide(server);

    if (server->app_visible && server->app.kind == SPIRAL_APP_NOTIFICATIONS) {
        spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        if (server->app.selected_rank >= server->app.cell_count) server->app.selected_rank = 0;
    }
    spiral_redraw(server);
    spiral_bus_dispatch(server);
}

bool spiral_toast_click(struct spiral_server *server, double x, double y) {
    if (!server->toast_id || !server->toast_node) return false;
    int nx = server->toast_node->node.x, ny = server->toast_node->node.y;
    if (x < nx || y < ny || x >= nx + TOAST_SIDE || y >= ny + TOAST_SIDE) return false;
    uint32_t id = server->toast_id;
    spiral_toast_hide(server);
    spiral_notify_activate(&server->notify, id);
    spiral_notifications_changed(server, 0);
    return true;
}

void spiral_toast_finish(struct spiral_server *server) {
    if (server->toast_timer) wl_event_source_remove(server->toast_timer);
    server->toast_timer = NULL;
}
