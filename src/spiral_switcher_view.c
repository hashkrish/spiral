#include <wlr/types/wlr_xcursor_manager.h>
#include "spiral_internal.h"
#include "spiral_render.h"
#include "spiral_switcher.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Mapped windows, most recently used first. */
static int collect(struct spiral_server *server, const struct spiral_toplevel *skip,
                   struct spiral_toplevel **out) {
    int n = 0;
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) n++;
    if (!n) return 0;
    struct spiral_switcher_entry *e = calloc((size_t)n, sizeof(*e));
    if (!e) return 0;
    n = 0;
    wl_list_for_each(tl, &server->toplevels, link) {
        if (tl->mapped && tl != skip) e[n++] = (struct spiral_switcher_entry){tl->mru, tl->seq, tl};
    }
    spiral_switcher_sort(e, n);
    if (n > SPIRAL_MAX_CELLS) n = SPIRAL_MAX_CELLS;
    for (int i = 0; i < n; i++) out[i] = e[i].window;
    free(e);
    return n;
}

static void compute_layout(struct spiral_server *server, int count) {
    struct spiral_output *out = spiral_primary_output(server);
    if (!out) return;
    spiral_layout_ui(&server->switcher.layout, count, out->width, out->height,
                     server->cfg.cell_size, server->cfg.cell_shrink, server->cfg.cell_gap);
}

/* Forget the session; the view underneath was never changed. */
static void end_session(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    sw->open = sw->visible = sw->drag = false;
    sw->selected = sw->origin = NULL;
    sw->keyboard = NULL;
    if (sw->timer) wl_event_source_timer_update(sw->timer, 0);
    if (sw->node) wlr_scene_node_set_enabled(&sw->node->node, false);
}

static void restore_view(struct spiral_server *server) {
    spiral_update_visibility(server);
    spiral_restore_keyboard_focus(server);
    spiral_redraw(server);
}

void spiral_switcher_cancel(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    if (!sw->open) return;
    struct spiral_toplevel *origin = sw->drag ? sw->origin : NULL;
    if (origin && origin->mapped) spiral_focus_toplevel(server, origin);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    end_session(server);
    restore_view(server);
}

void spiral_switcher_commit(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    if (!sw->open) return;
    struct spiral_toplevel *tl = sw->selected;
    bool drag = sw->drag;
    if (server->locked || server->layer_focus || !tl || !tl->mapped) {
        spiral_switcher_cancel(server);
        return;
    }
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    end_session(server);
    if (drag) {
        if (server->focused == tl) tl->mru = ++server->focus_serial;
    } else if (!(spiral_client_view(server) && server->focused == tl)) {
        /* An open menu would otherwise keep the keyboard. */
        if (!server->seat->drag) {
            wlr_seat_keyboard_end_grab(server->seat);
            wlr_seat_pointer_end_grab(server->seat);
        }
        spiral_focus_toplevel(server, tl);
        return;
    }
    restore_view(server);
}

static void show(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    if (!sw->open || sw->visible || sw->drag) return;
    struct spiral_toplevel *list[SPIRAL_MAX_CELLS];
    compute_layout(server, collect(server, NULL, list));
    sw->visible = true;
    wl_event_source_timer_update(sw->timer, 0);
    if (!server->seat->drag) {
        wlr_seat_keyboard_end_grab(server->seat);
        if (!server->seat->pointer_state.button_count) wlr_seat_pointer_clear_focus(server->seat);
    }
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    restore_view(server);
}

static int handle_timer(void *data) {
    struct spiral_server *server = data;
    struct spiral_switcher *sw = &server->switcher;
    if (!sw->open) return 0;
    if (sw->keyboard && !(wlr_keyboard_get_modifiers(sw->keyboard) & WLR_MODIFIER_ALT))
        spiral_switcher_commit(server);
    else
        show(server);
    return 0;
}

void spiral_switcher_open(struct spiral_server *server, bool backward) {
    struct spiral_switcher *sw = &server->switcher;
    if (sw->open || server->locked || server->layer_focus || !sw->timer) return;
    struct spiral_toplevel *list[SPIRAL_MAX_CELLS];
    int n = collect(server, NULL, list);
    bool current = n && spiral_client_view(server) && list[0] == server->focused;
    int rank = spiral_switcher_initial_rank(n, current, backward);
    if (rank < 0) return;
    sw->open = true;
    sw->rank = rank;
    sw->selected = list[rank];
    sw->keyboard = wlr_seat_get_keyboard(server->seat);
    sw->active_is_keyboard = true;
    server->pending_g = false;
    /* A drag needs the target window under the pointer, so switch at once. */
    sw->drag = server->seat->drag != NULL;
    if (sw->drag) {
        sw->origin = server->focused;
        spiral_focus_toplevel(server, sw->selected);
    } else {
        wl_event_source_timer_update(sw->timer, SPIRAL_SWITCHER_DELAY_MS);
    }
}

void spiral_switcher_select(struct spiral_server *server, int rank, bool keyboard) {
    struct spiral_switcher *sw = &server->switcher;
    struct spiral_toplevel *list[SPIRAL_MAX_CELLS];
    int n = collect(server, NULL, list);
    if (!sw->open || rank < 0 || rank >= n) return;
    sw->rank = rank;
    sw->selected = list[rank];
    sw->active_is_keyboard = keyboard;
    if (sw->drag) spiral_focus_toplevel(server, sw->selected);
    else if (sw->visible) spiral_redraw(server);
    else show(server);
}

int spiral_switcher_count(struct spiral_server *server) {
    struct spiral_toplevel *list[SPIRAL_MAX_CELLS];
    return collect(server, NULL, list);
}

void spiral_switcher_show_now(struct spiral_server *server) {
    show(server);
}

void spiral_switcher_close_selected(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    if (!sw->open || sw->drag || !sw->selected) return;
    show(server);
    spiral_tl_close(sw->selected);
}

/* A window appeared, or (gone != NULL) is going away. */
void spiral_switcher_windows_changed(struct spiral_server *server,
                                     const struct spiral_toplevel *gone) {
    struct spiral_switcher *sw = &server->switcher;
    if (!sw->open) return;
    if (gone && sw->origin == gone) sw->origin = NULL;
    struct spiral_toplevel *list[SPIRAL_MAX_CELLS];
    int n = collect(server, gone, list);
    int found = -1;
    for (int i = 0; i < n; i++) {
        if (list[i] == sw->selected) found = i;
    }
    int rank = spiral_switcher_reselect(found, sw->rank, n);
    if (rank < 0) {
        sw->selected = NULL;
        spiral_switcher_cancel(server);
        return;
    }
    sw->rank = rank;
    sw->selected = list[rank];
    if (sw->visible) {
        compute_layout(server, n);
        spiral_redraw(server);
    }
}

void spiral_switcher_modifiers(struct spiral_server *server, struct wlr_keyboard *kb) {
    if (server->switcher.open && server->switcher.keyboard == kb &&
        !(wlr_keyboard_get_modifiers(kb) & WLR_MODIFIER_ALT))
        spiral_switcher_commit(server);
}

void spiral_switcher_swallow_key(struct spiral_server *server, uint32_t keycode) {
    struct spiral_switcher *sw = &server->switcher;
    if (sw->swallow_count < (int)(sizeof(sw->swallow) / sizeof(sw->swallow[0])))
        sw->swallow[sw->swallow_count++] = keycode;
}

bool spiral_switcher_unswallow_key(struct spiral_server *server, uint32_t keycode) {
    struct spiral_switcher *sw = &server->switcher;
    for (int i = 0; i < sw->swallow_count; i++) {
        if (sw->swallow[i] != keycode) continue;
        sw->swallow[i] = sw->swallow[--sw->swallow_count];
        return true;
    }
    return false;
}

void spiral_switcher_motion(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    int rank = spiral_hit_test(&sw->layout, server->cursor->x, server->cursor->y);
    if (rank >= spiral_switcher_count(server)) rank = -1;
    if (rank >= 0 && (rank != sw->rank || sw->active_is_keyboard))
        spiral_switcher_select(server, rank, false);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, rank >= 0 ? "pointer" : "default");
}

void spiral_switcher_click(struct spiral_server *server, uint32_t button) {
    struct spiral_switcher *sw = &server->switcher;
    int rank = spiral_hit_test(&sw->layout, server->cursor->x, server->cursor->y);
    if (rank >= spiral_switcher_count(server)) rank = -1;
    if (rank < 0) {
        if (button == BTN_LEFT) spiral_switcher_cancel(server);
        return;
    }
    if (button != BTN_LEFT && button != BTN_MIDDLE) return;
    spiral_switcher_select(server, rank, false);
    if (button == BTN_LEFT) spiral_switcher_commit(server);
    else spiral_switcher_close_selected(server);
}

/* App name and icon from the .desktop entry, looked up once per window. */
static void load_meta(struct spiral_server *server, struct spiral_toplevel *tl,
                      const struct spiral_desktop_entry *entries, size_t count) {
    const char *app_id = spiral_tl_app_id(tl);
    const struct spiral_desktop_entry *de =
        spiral_desktop_find_for_usage(entries, count, app_id, NULL, NULL);
    const struct spiral_widget_def *w =
        tl->widget_idx >= 0 && (size_t)tl->widget_idx < server->cfg.widget_count
            ? &server->cfg.widgets[tl->widget_idx] : NULL;
    const char *name = de ? de->name : w ? w->title : app_id;
    const char *icon = de && de->icon[0] ? de->icon : w && w->icon_name[0] ? w->icon_name : app_id;
    snprintf(tl->app_name, sizeof(tl->app_name), "%s", name ? name : "");
    tl->icon_path[0] = '\0';
    if (icon) spiral_resolve_app_icon(icon, tl->icon_path, sizeof(tl->icon_path));
    tl->meta_done = true;
}

void spiral_switcher_render(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    struct spiral_output *out = spiral_primary_output(server);
    if (!sw->visible || !sw->dirty || !out) return;
    struct spiral_toplevel *list[SPIRAL_MAX_CELLS];
    int n = collect(server, NULL, list);
    struct spiral_switcher_window *windows = calloc(SPIRAL_MAX_CELLS, sizeof(*windows));
    struct spiral_screen_spec *screen = malloc(sizeof(*screen));
    if (!windows || !screen) {
        free(windows);
        free(screen);
        return;
    }
    struct spiral_desktop_entry *entries = NULL;
    size_t count = 0;
    for (int i = 0; i < n; i++) {
        struct spiral_toplevel *tl = list[i];
        if (!tl->meta_done) {
            if (!entries) {
                entries = calloc(SPIRAL_APP_MAX_DESKTOP, sizeof(*entries));
                if (entries) count = spiral_desktop_scan(entries, SPIRAL_APP_MAX_DESKTOP);
            }
            load_meta(server, tl, entries, count);
        }
        const char *title = spiral_tl_title(tl);
        snprintf(windows[i].title, sizeof(windows[i].title), "%s", title ? title : "");
        snprintf(windows[i].app_name, sizeof(windows[i].app_name), "%s", tl->app_name);
        snprintf(windows[i].icon_path, sizeof(windows[i].icon_path), "%s", tl->icon_path);
        windows[i].current = tl == server->focused;
    }
    free(entries);
    spiral_switcher_build_screen(windows, n, sw->rank, sw->active_is_keyboard, screen);
    compute_layout(server, n);
    struct wlr_buffer *buf = spiral_render_screen_buffer(out->width, out->height,
                                                         &server->cfg, &sw->layout, screen);
    spiral_set_scene_buffer(server, &sw->node, server->overlay_tree, buf,
                            0, 0, out->width, out->height);
    if (sw->node) {
        wlr_scene_node_set_enabled(&sw->node->node, true);
        wlr_scene_node_raise_to_top(&sw->node->node);
    }
    sw->dirty = false;
    free(windows);
    free(screen);
}

void spiral_switcher_init(struct spiral_server *server) {
    server->switcher.timer = wl_event_loop_add_timer(server->event_loop, handle_timer, server);
}

void spiral_switcher_finish(struct spiral_server *server) {
    struct spiral_switcher *sw = &server->switcher;
    sw->open = sw->visible = false;
    if (sw->timer) wl_event_source_remove(sw->timer);
    sw->timer = NULL;
}
