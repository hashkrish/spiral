#define _GNU_SOURCE
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/xwayland.h>
#include "spiral_internal.h"
#include "spiral_capture.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* Wayland and X11 windows differ only in these few operations. */
struct wlr_surface *spiral_tl_surface(const struct spiral_toplevel *tl) {
    return tl->xsurface ? tl->xsurface->surface : tl->xdg_toplevel->base->surface;
}

const char *spiral_tl_app_id(const struct spiral_toplevel *tl) {
    return tl->xsurface ? tl->xsurface->class : tl->xdg_toplevel->app_id;
}

const char *spiral_tl_title(const struct spiral_toplevel *tl) {
    return tl->xsurface ? tl->xsurface->title : tl->xdg_toplevel->title;
}

void spiral_tl_set_activated(struct spiral_toplevel *tl, bool activated) {
    if (tl->xsurface) {
        wlr_xwayland_surface_activate(tl->xsurface, activated);
        if (activated) {
            wlr_xwayland_surface_restack(tl->xsurface, NULL, XCB_STACK_MODE_ABOVE);
            if (wlr_xwayland_surface_icccm_input_model(tl->xsurface) ==
                WLR_ICCCM_INPUT_MODEL_GLOBAL)
                wlr_xwayland_surface_offer_focus(tl->xsurface);
        }
    } else if (tl->xdg_toplevel->base->initialized) {
        wlr_xdg_toplevel_set_activated(tl->xdg_toplevel, activated);
    }
}

void spiral_tl_close(struct spiral_toplevel *tl) {
    if (tl->xsurface) wlr_xwayland_surface_close(tl->xsurface);
    else wlr_xdg_toplevel_send_close(tl->xdg_toplevel);
}

void spiral_keyboard_enter(struct spiral_server *server, struct wlr_surface *surface) {
    struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
    if (server->locked || !surface) return;
    if (kb) {
        /* Leave out keys the switcher consumed. */
        uint32_t keys[WLR_KEYBOARD_KEYS_CAP];
        size_t n = 0;
        for (size_t i = 0; i < kb->num_keycodes; i++) {
            bool swallowed = false;
            for (int j = 0; j < server->switcher.swallow_count; j++)
                swallowed |= server->switcher.swallow[j] == kb->keycodes[i];
            if (!swallowed) keys[n++] = kb->keycodes[i];
        }
        wlr_seat_keyboard_notify_enter(server->seat, surface, keys, n, &kb->modifiers);
    } else {
        wlr_seat_keyboard_notify_enter(server->seat, surface, NULL, 0, NULL);
    }
}

/* One place decides who receives keys: lock, then layer surface, then window. */
void spiral_restore_keyboard_focus(struct spiral_server *server) {
    if (!server->locked && server->layer_focus) {
        spiral_keyboard_enter(server, server->layer_focus->layer_surface->surface);
    } else if (!server->locked && spiral_app_view(server) && server->focused &&
               server->focused->mapped) {
        spiral_keyboard_enter(server, spiral_tl_surface(server->focused));
    } else {
        wlr_seat_keyboard_clear_focus(server->seat);
    }
}

bool spiral_match_widget_toplevel(const struct spiral_config *cfg,
                                  int widget_idx,
                                  const struct spiral_toplevel *tl) {
    if (widget_idx < 0 || (size_t)widget_idx >= cfg->widget_count) return false;
    if (!cfg->widgets[widget_idx].enabled ||
        cfg->widgets[widget_idx].kind == WIDGET_AI ||
        cfg->widgets[widget_idx].kind == WIDGET_SETTINGS)
        return false;
    /* Several widgets launch the same terminal binary. Its app_id is ambiguous. */
    if (tl->widget_idx >= 0) return tl->widget_idx == widget_idx;
    const char *hint = cfg->widgets[widget_idx].app_id;
    if (!hint[0]) return false;
    if (cfg->widgets[widget_idx].kind != WIDGET_TERMINAL) {
        for (size_t i = 0; i < cfg->widget_count; i++) {
            if (cfg->widgets[i].kind == WIDGET_TERMINAL &&
                strcasecmp(hint, cfg->widgets[i].app_id) == 0) return false;
        }
    }
    const char *app_id = spiral_tl_app_id(tl), *title = spiral_tl_title(tl);
    if (app_id && strcasecmp(app_id, hint) == 0) return true;
    if (app_id && strstr(app_id, hint) != NULL) return true;
    if (title && strstr(title, hint) != NULL) return true;
    return false;
}

void spiral_record_focus_dwell(struct spiral_server *server, struct spiral_toplevel *tl) {
    if (!tl || tl->focus_start == 0) return;
    time_t now = time(NULL);
    time_t end_ts = server->is_idle && server->idle_since > 0 ? server->idle_since : now;
    double secs = difftime(end_ts, tl->focus_start);
    tl->focus_start = 0;
    if (secs >= 1.0) {
        const char *app_id = spiral_tl_app_id(tl);
        const char *title = spiral_tl_title(tl);
        spiral_learner_record_app_dwell(&server->learner, tl->widget_idx, app_id, title, secs, now);
        server->auto_add_dirty = true;
        spiral_refresh_and_rank(server);
    }
}

void spiral_fit_toplevel(struct spiral_server *server, struct spiral_toplevel *tl) {
    struct spiral_output *out = spiral_primary_output(server);
    if (!out) return;
    struct wlr_box box = out->usable;
    if (wlr_box_empty(&box)) wlr_output_layout_get_box(server->output_layout, out->wlr_output, &box);
    if (wlr_box_empty(&box)) return;

    if (tl->xsurface) {
        if (!tl->mapped || !tl->scene_tree) return;
        /* Dialogs keep their size, centered; other windows fill the screen. */
        if (tl->xsurface->parent && !tl->xsurface->fullscreen) {
            int w = tl->xsurface->width < box.width ? tl->xsurface->width : box.width;
            int h = tl->xsurface->height < box.height ? tl->xsurface->height : box.height;
            box = (struct wlr_box){box.x + (box.width - w) / 2, box.y + (box.height - h) / 2, w, h};
        }
        wlr_scene_node_set_position(&tl->scene_tree->node, box.x, box.y);
        wlr_xwayland_surface_configure(tl->xsurface, box.x, box.y, box.width, box.height);
        return;
    }
    if (!tl->xdg_toplevel->base->initialized) return;
    wlr_scene_node_set_position(&tl->scene_tree->node, box.x, box.y);
    wlr_xdg_toplevel_set_size(tl->xdg_toplevel, box.width, box.height);
    wlr_xdg_toplevel_set_fullscreen(tl->xdg_toplevel, true);
}

void spiral_focus_toplevel(struct spiral_server *server, struct spiral_toplevel *tl) {
    if (!tl || !tl->mapped || server->locked) return;

    if (server->focused && server->focused != tl) {
        spiral_record_focus_dwell(server, server->focused);
        spiral_tl_set_activated(server->focused, false);
    }

    server->focused = tl;
    /* Order stays put while the switcher walks it during a drag. */
    if (!server->switcher.open) tl->mru = ++server->focus_serial;
    server->home_visible = false;
    server->settings_visible = false;
    server->app_visible = false;
    server->prompt_active = false;
    tl->focus_start = time(NULL);
    spiral_learner_record_focus(&server->learner, tl->widget_idx,
                                spiral_tl_app_id(tl), spiral_tl_title(tl), tl->focus_start);
    server->auto_add_dirty = true;

    spiral_fit_toplevel(server, tl);
    spiral_tl_set_activated(tl, true);
    wlr_scene_node_raise_to_top(&tl->scene_tree->node);
    spiral_update_visibility(server);
    spiral_restore_keyboard_focus(server);
    spiral_redraw(server);
}

static bool grant_focus(struct spiral_server *server, struct spiral_toplevel *tl) {
    if (!server->launch_session || spiral_monotonic_seconds() >= server->launch_deadline ||
        server->locked || server->switcher.open ||
        server->settings_visible || server->prompt_active || server->search.active ||
        (server->app_visible && server->app.input_mode != AINPUT_NONE)) return false;
    server->launch_session = 0;
    if (server->last_launched_widget >= 0) tl->widget_idx = server->last_launched_widget;
    spiral_focus_toplevel(server, tl);
    return true;
}

/* Grant only if pid belongs to the session Spiral just launched. */
bool spiral_grant_focus(struct spiral_server *server, struct spiral_toplevel *tl, pid_t pid) {
    return server->launch_session > 0 && pid > 0 && getsid(pid) == server->launch_session &&
           grant_focus(server, tl);
}

const char *spiral_issue_activation(struct spiral_server *server) {
    if (server->locked || !server->activation) return NULL;
    struct wlr_xdg_activation_token_v1 *token = wlr_xdg_activation_token_v1_create(server->activation);
    if (!token) return NULL;
    snprintf(server->launch_token, sizeof(server->launch_token), "%s",
             wlr_xdg_activation_token_v1_get_name(token));
    server->launch_session = -1; /* token only: no process session to match */
    server->launch_deadline = spiral_monotonic_seconds() + 10;
    server->last_launched_widget = -1;
    return server->launch_token;
}

static void handle_request_activate(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, request_activate);
    struct wlr_xdg_activation_v1_request_activate_event *ev = data;
    if (!server->launch_session ||
        strcmp(server->launch_token, wlr_xdg_activation_token_v1_get_name(ev->token))) return;
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        if (tl->mapped && spiral_tl_surface(tl) == ev->surface) {
            grant_focus(server, tl);
            return;
        }
    }
}

static void handle_toplevel_map(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, map);
    struct spiral_server *server = tl->server;
    (void)data;

    tl->mapped = true;
    spiral_capture_window_mapped(tl);
    spiral_switcher_windows_changed(server, NULL);
    pid_t pid = 0;
    wl_client_get_credentials(wl_resource_get_client(tl->xdg_toplevel->resource), &pid, NULL, NULL);
    if (spiral_grant_focus(server, tl, pid)) return;
    spiral_update_visibility(server);
}

void spiral_toplevel_unmapped(struct spiral_server *server, struct spiral_toplevel *tl) {
    spiral_switcher_windows_changed(server, tl);
    if (server->focused == tl) {
        spiral_record_focus_dwell(server, tl);
        server->focused = NULL;
        if (spiral_client_view(server)) spiral_show_home(server);
    } else {
        spiral_redraw(server);
    }
}

static void handle_toplevel_unmap(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, unmap);
    (void)data;
    tl->mapped = false;
    spiral_capture_window_unmapped(tl);
    spiral_toplevel_unmapped(tl->server, tl);
}

static void handle_toplevel_commit(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, commit);
    (void)data;
    if (tl->xdg_toplevel->base->initial_commit && tl->xdg_toplevel->base->initialized) {
        struct wlr_xdg_toplevel_decoration_v1 *deco;
        wl_list_for_each(deco, &tl->server->deco_mgr->decorations, link) {
            if (deco->toplevel == tl->xdg_toplevel) {
                wlr_xdg_toplevel_decoration_v1_set_mode(
                    deco, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
            }
        }
        spiral_fit_toplevel(tl->server, tl);
        wlr_xdg_surface_schedule_configure(tl->xdg_toplevel->base);
    }
}

static void handle_toplevel_request_fullscreen(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, request_fullscreen);
    (void)data;
    spiral_fit_toplevel(tl->server, tl);
}

static void toplevel_meta_changed(struct spiral_toplevel *tl) {
    tl->meta_done = false;
    if (tl->server->switcher.visible) spiral_redraw(tl->server);
}

static void handle_toplevel_title(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, set_title);
    (void)data;
    if (tl->server->switcher.visible) spiral_redraw(tl->server);
    spiral_capture_window_meta(tl);
}

static void handle_toplevel_app_id(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, set_app_id);
    (void)data;
    spiral_capture_window_meta(tl);
    toplevel_meta_changed(tl);
}

static void handle_toplevel_destroy(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, destroy);
    struct spiral_server *server = tl->server;
    (void)data;

    if (server->focused == tl) {
        spiral_record_focus_dwell(server, tl);
        server->focused = NULL;
    }
    spiral_capture_window_unmapped(tl);
    wl_list_remove(&tl->map.link);
    wl_list_remove(&tl->unmap.link);
    wl_list_remove(&tl->commit.link);
    wl_list_remove(&tl->destroy.link);
    wl_list_remove(&tl->request_fullscreen.link);
    wl_list_remove(&tl->set_title.link);
    wl_list_remove(&tl->set_app_id.link);
    wl_list_remove(&tl->link);
    spiral_switcher_windows_changed(server, tl);
    free(tl);

    if (!server->focused && !server->home_visible && !server->settings_visible && !server->app_visible) {
        spiral_show_home(server);
    } else {
        spiral_redraw(server);
    }
}

static void handle_new_xdg_toplevel(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, new_xdg_toplevel);
    struct wlr_xdg_toplevel *xdg_tl = data;

    struct spiral_toplevel *tl = calloc(1, sizeof(*tl));
    tl->server = server;
    tl->xdg_toplevel = xdg_tl;
    tl->widget_idx = -1;
    tl->seq = ++server->window_serial;
    tl->scene_tree = wlr_scene_xdg_surface_create(server->app_tree, xdg_tl->base);
    tl->scene_tree->node.data = tl;
    xdg_tl->base->data = tl->scene_tree;

    tl->map.notify = handle_toplevel_map;
    wl_signal_add(&xdg_tl->base->surface->events.map, &tl->map);
    tl->unmap.notify = handle_toplevel_unmap;
    wl_signal_add(&xdg_tl->base->surface->events.unmap, &tl->unmap);
    tl->commit.notify = handle_toplevel_commit;
    wl_signal_add(&xdg_tl->base->surface->events.commit, &tl->commit);
    tl->destroy.notify = handle_toplevel_destroy;
    wl_signal_add(&xdg_tl->events.destroy, &tl->destroy);
    tl->request_fullscreen.notify = handle_toplevel_request_fullscreen;
    wl_signal_add(&xdg_tl->events.request_fullscreen, &tl->request_fullscreen);
    tl->set_title.notify = handle_toplevel_title;
    wl_signal_add(&xdg_tl->events.set_title, &tl->set_title);
    tl->set_app_id.notify = handle_toplevel_app_id;
    wl_signal_add(&xdg_tl->events.set_app_id, &tl->set_app_id);

    wl_list_insert(&server->toplevels, &tl->link);
}

struct spiral_popup {
    struct spiral_server *server;
    struct wlr_xdg_popup *popup;
    struct wl_listener commit;
    struct wl_listener reposition;
    struct wl_listener destroy;
};

/* Flip, slide or resize a popup, as its client allows, to keep it on screen. */
static void unconstrain_popup(struct spiral_popup *p) {
    struct spiral_server *server = p->server;
    struct wlr_surface *root = p->popup->parent;
    struct wlr_xdg_surface *xdg;
    while ((xdg = wlr_xdg_surface_try_from_wlr_surface(root)) && xdg->role == WLR_XDG_SURFACE_ROLE_POPUP) {
        if (!xdg->popup || !xdg->popup->parent) return;
        root = xdg->popup->parent;
    }

    struct wlr_box box = {0};
    struct wlr_scene_tree *tree = NULL;
    int off_x = 0, off_y = 0;
    if (xdg) {
        struct spiral_output *out = spiral_primary_output(server);
        if (out) box = out->usable;
        tree = xdg->data;
        /* The tree sits at the window geometry; the box is relative to the surface. */
        off_x = xdg->geometry.x;
        off_y = xdg->geometry.y;
    } else {
        struct spiral_layer *l;
        wl_list_for_each(l, &server->layers, link) {
            if (l->layer_surface->surface != root) continue;
            wlr_output_layout_get_box(server->output_layout, l->layer_surface->output, &box);
            tree = l->scene->tree;
        }
    }
    if (!tree || wlr_box_empty(&box)) return;
    int x = 0, y = 0;
    wlr_scene_node_coords(&tree->node, &x, &y);
    box.x += off_x - x;
    box.y += off_y - y;
    wlr_xdg_popup_unconstrain_from_box(p->popup, &box);
}

static void handle_popup_commit(struct wl_listener *listener, void *data) {
    struct spiral_popup *p = wl_container_of(listener, p, commit);
    if (!p->popup->base->initial_commit) return;
    unconstrain_popup(p);
    wlr_xdg_surface_schedule_configure(p->popup->base);
}

static void handle_popup_reposition(struct wl_listener *listener, void *data) {
    struct spiral_popup *p = wl_container_of(listener, p, reposition);
    unconstrain_popup(p);
}

static void handle_popup_destroy(struct wl_listener *listener, void *data) {
    struct spiral_popup *p = wl_container_of(listener, p, destroy);
    wl_list_remove(&p->commit.link);
    wl_list_remove(&p->reposition.link);
    wl_list_remove(&p->destroy.link);
    free(p);
}

/* Attach a popup to its parent's scene tree and answer its first commit. */
void spiral_popup_setup(struct spiral_server *server, struct wlr_xdg_popup *popup,
                        struct wlr_scene_tree *parent) {
    struct spiral_popup *p = calloc(1, sizeof(*p));
    if (!p) return;
    p->server = server;
    p->popup = popup;
    popup->base->data = wlr_scene_xdg_surface_create(parent, popup->base);
    p->commit.notify = handle_popup_commit;
    wl_signal_add(&popup->base->surface->events.commit, &p->commit);
    p->reposition.notify = handle_popup_reposition;
    wl_signal_add(&popup->events.reposition, &p->reposition);
    p->destroy.notify = handle_popup_destroy;
    wl_signal_add(&popup->events.destroy, &p->destroy);
}

static void handle_new_xdg_popup(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, new_xdg_popup);
    struct wlr_xdg_popup *popup = data;
    if (!popup->parent) return; /* layer-shell popups are set up by spiral_layer.c */
    struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(popup->parent);
    if (!parent || !parent->data) return;
    spiral_popup_setup(server, popup, parent->data);
}

struct spiral_decoration {
    struct wlr_xdg_toplevel_decoration_v1 *deco;
    struct wl_listener request_mode;
    struct wl_listener destroy;
};

static void handle_decoration_request_mode(struct wl_listener *listener, void *data) {
    struct spiral_decoration *sd = wl_container_of(listener, sd, request_mode);
    (void)data;
    if (sd->deco->toplevel->base->initialized) {
        wlr_xdg_toplevel_decoration_v1_set_mode(
            sd->deco, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
}

static void handle_decoration_destroy(struct wl_listener *listener, void *data) {
    struct spiral_decoration *sd = wl_container_of(listener, sd, destroy);
    (void)data;
    wl_list_remove(&sd->request_mode.link);
    wl_list_remove(&sd->destroy.link);
    free(sd);
}

static void handle_new_decoration(struct wl_listener *listener, void *data) {
    (void)listener;
    struct wlr_xdg_toplevel_decoration_v1 *deco = data;
    struct spiral_decoration *sd = calloc(1, sizeof(*sd));
    if (!sd) return;
    sd->deco = deco;
    sd->request_mode.notify = handle_decoration_request_mode;
    wl_signal_add(&deco->events.request_mode, &sd->request_mode);
    sd->destroy.notify = handle_decoration_destroy;
    wl_signal_add(&deco->events.destroy, &sd->destroy);

    if (deco->toplevel->base->initialized) {
        wlr_xdg_toplevel_decoration_v1_set_mode(
            deco, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
}

/* The layer-shell setup stays here so that globals are created in a fixed order. */
int spiral_window_init(struct spiral_server *server) {
    wl_list_init(&server->toplevels);
    server->activation = wlr_xdg_activation_v1_create(server->wl_display);
    if (!server->activation) return -1;
    server->activation->token_timeout_msec = 10000;
    spiral_layer_init(server);
    server->request_activate.notify = handle_request_activate;
    wl_signal_add(&server->activation->events.request_activate, &server->request_activate);

    server->xdg_shell = wlr_xdg_shell_create(server->wl_display, 3);
    server->new_xdg_toplevel.notify = handle_new_xdg_toplevel;
    wl_signal_add(&server->xdg_shell->events.new_toplevel, &server->new_xdg_toplevel);
    server->new_xdg_popup.notify = handle_new_xdg_popup;
    wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);

    server->deco_mgr = wlr_xdg_decoration_manager_v1_create(server->wl_display);
    server->new_decoration.notify = handle_new_decoration;
    wl_signal_add(&server->deco_mgr->events.new_toplevel_decoration, &server->new_decoration);
    return 0;
}

void spiral_window_finish(struct spiral_server *server) {
    if (server->activation) wl_list_remove(&server->request_activate.link);
    if (server->xdg_shell) {
        wl_list_remove(&server->new_xdg_toplevel.link);
        wl_list_remove(&server->new_xdg_popup.link);
    }
    if (server->deco_mgr) wl_list_remove(&server->new_decoration.link);
}
