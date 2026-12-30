#define _GNU_SOURCE
#include "spiral_internal.h"
#include "spiral_db.h"
#include "spiral_render.h"

#include <stdio.h>

#define TOAST_SIDE 200
#define TOAST_MARGIN 16
#define TOAST_MS 6000

void spiral_toast_hide(struct spiral_server *server) {
    server->toast_id = 0;
    if (server->toast_node) wlr_scene_node_set_enabled(&server->toast_node->node, false);
}

static int handle_timeout(void *data);

static void show(struct spiral_server *server, const struct spiral_notification *n, bool arm) {
    struct spiral_output *out = spiral_primary_output(server);
    if (!out) return;
    if (n->id != server->toast_id) {
        const struct spiral_notification *old = spiral_notify_find(&server->notify, server->toast_id);
        if (old && old->critical) server->toast_resume = old->id;
    }
    struct spiral_tile_spec tile = {0};
    tile.icon = DS_ICON_BELL;
    tile.meter = -1.0;
    tile.is_alert = n->critical;
    tile.title_scale = 0.085;
    snprintf(tile.title, sizeof(tile.title), "%.63s", n->summary);
    const char *app = n->app[0] ? n->app : "Notification";
    if (n->action_count)
        snprintf(tile.subline, sizeof(tile.subline), "%d action%s · %s", n->action_count,
                 n->action_count == 1 ? "" : "s", app);
    else
        snprintf(tile.subline, sizeof(tile.subline), "%s", app);
    snprintf(tile.accent_hex, sizeof(tile.accent_hex), "#ffd76e");
    snprintf(tile.preview_text, sizeof(tile.preview_text), "%s", n->body);

    struct wlr_buffer *buf = spiral_render_toast(TOAST_SIDE, &server->cfg, &tile);
    int x = out->usable.x + out->usable.width - TOAST_SIDE - TOAST_MARGIN;
    spiral_set_scene_buffer(server, &server->toast_node, server->toast_tree, buf,
                            x, out->usable.y + TOAST_MARGIN, TOAST_SIDE, TOAST_SIDE);
    if (!server->toast_node) return;
    wlr_scene_node_set_enabled(&server->toast_node->node, true);
    server->toast_id = n->id;
    if (!arm) return;

    if (!server->toast_timer)
        server->toast_timer = wl_event_loop_add_timer(server->event_loop, handle_timeout, server);
    /* Critical notifications stay until dismissed. */
    if (server->toast_timer)
        wl_event_source_timer_update(server->toast_timer, n->critical ? 0 : TOAST_MS);
}

/* A critical notification stays until clicked, so bring it back. */
static void resume_critical(struct spiral_server *server) {
    const struct spiral_notification *n = spiral_notify_find(&server->notify, server->toast_resume);
    server->toast_resume = 0;
    if (n && n->critical && !server->locked && !server->toast_id) show(server, n, true);
}

static int handle_timeout(void *data) {
    spiral_toast_hide(data);
    resume_critical(data);
    return 0;
}

void spiral_toast_message(struct spiral_server *server, const char *title,
                          const char *body, bool alert) {
    /* The id matches nothing in the store, so clicking only dismisses it. */
    struct spiral_notification n = {.id = UINT32_MAX, .app = "Spiral", .critical = alert};
    spiral_notify_copy(n.summary, sizeof(n.summary), title);
    spiral_notify_copy(n.body, sizeof(n.body), body);
    show(server, &n, true);
    if (alert && server->toast_timer) wl_event_source_timer_update(server->toast_timer, TOAST_MS);
    spiral_redraw(server);
}

void spiral_toast_refresh(struct spiral_server *server) {
    struct spiral_notification *n = server->toast_id ?
        spiral_notify_find(&server->notify, server->toast_id) : NULL;
    if (n) show(server, n, false);
}

static int handle_persist(void *data) {
    struct spiral_server *server = data;
    server->notify_save_pending = false;
    if (server->notify.dirty)
        spiral_db_save_notifications(&server->notify, server->cfg.state_path,
                                     server->cfg.save_notifications);
    return 0;
}

void spiral_notifications_persist(struct spiral_server *server) {
    if (!server->notify.dirty || server->notify_save_pending || !server->event_loop) return;
    if (!server->notify_save_timer)
        server->notify_save_timer = wl_event_loop_add_timer(server->event_loop, handle_persist, server);
    if (!server->notify_save_timer) return;
    server->notify_save_pending = true; /* don't let a busy sender postpone it forever */
    wl_event_source_timer_update(server->notify_save_timer, 1000);
}

/* Call after any change to the store; new_id is the notification just posted. */
void spiral_notifications_changed(struct spiral_server *server, uint32_t new_id) {
    struct spiral_notification *n = new_id ? spiral_notify_find(&server->notify, new_id) : NULL;
    if (n && !server->locked && (!server->notify.do_not_disturb || n->critical))
        show(server, n, true);
    else if (server->toast_id && !spiral_notify_find(&server->notify, server->toast_id)) {
        spiral_toast_hide(server);
        resume_critical(server);
    }

    if (server->app_visible && server->app.kind == SPIRAL_APP_NOTIFICATIONS) {
        spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        if (server->app.selected_rank >= server->app.cell_count) server->app.selected_rank = 0;
    }
    spiral_notifications_persist(server);
    spiral_redraw(server);
    spiral_bus_dispatch(server);
}

bool spiral_toast_click(struct spiral_server *server, double x, double y, bool details) {
    if (!server->toast_id || !server->toast_node) return false;
    int nx = server->toast_node->node.x, ny = server->toast_node->node.y;
    if (x < nx || y < ny || x >= nx + TOAST_SIDE || y >= ny + TOAST_SIDE) return false;
    uint32_t id = server->toast_id;
    spiral_switcher_cancel(server); /* first: ending a drag switch refocuses a window */
    spiral_toast_hide(server);
    const struct spiral_notification *n = spiral_notify_find(&server->notify, id);
    /* With actions but no default one, dismissing on click would throw them away. */
    if (n && (details || (!n->has_default_action && n->action_count))) {
        spiral_show_app(server, SPIRAL_APP_NOTIFICATIONS);
        spiral_apps_show_notification(&server->app, &server->cfg, &server->widgets, id);
    } else {
        spiral_notify_activate(&server->notify, id);
    }
    spiral_notifications_changed(server, 0);
    resume_critical(server);
    return true;
}

void spiral_toast_finish(struct spiral_server *server) {
    if (server->toast_timer) wl_event_source_remove(server->toast_timer);
    server->toast_timer = NULL;
    if (server->notify_save_timer) wl_event_source_remove(server->notify_save_timer);
    server->notify_save_timer = NULL;
}
