#define _GNU_SOURCE
#include <spawn.h>
#include <sys/wait.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/xwayland.h>
#include "spiral_compositor.h"
#include "spiral_input.h"
#include "spiral_render.h"
#include "spiral_ui.h"
#include "spiral_media.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

/* The oldest output: it sits at the layout origin and carries Spiral's UI. */
struct spiral_output *spiral_primary_output(struct spiral_server *server) {
    if (wl_list_empty(&server->outputs)) return NULL;
    return wl_container_of(server->outputs.next, (struct spiral_output *)NULL, link);
}
#define primary_output spiral_primary_output

/* Wayland and X11 windows differ only in these few operations. */
static struct wlr_surface *tl_surface(const struct spiral_toplevel *tl) {
    return tl->xsurface ? tl->xsurface->surface : tl->xdg_toplevel->base->surface;
}

static const char *tl_app_id(const struct spiral_toplevel *tl) {
    return tl->xsurface ? tl->xsurface->class : tl->xdg_toplevel->app_id;
}

static const char *tl_title(const struct spiral_toplevel *tl) {
    return tl->xsurface ? tl->xsurface->title : tl->xdg_toplevel->title;
}

static void tl_set_activated(struct spiral_toplevel *tl, bool activated) {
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

static void tl_close(struct spiral_toplevel *tl) {
    if (tl->xsurface) wlr_xwayland_surface_close(tl->xsurface);
    else wlr_xdg_toplevel_send_close(tl->xdg_toplevel);
}

bool spiral_app_view(const struct spiral_server *server) {
    return !server->home_visible && !server->settings_visible && !server->app_visible;
}

void spiral_keyboard_enter(struct spiral_server *server, struct wlr_surface *surface) {
    struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
    if (server->locked || !surface) return;
    if (kb) {
        wlr_seat_keyboard_notify_enter(server->seat, surface, kb->keycodes,
                                       kb->num_keycodes, &kb->modifiers);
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
        spiral_keyboard_enter(server, tl_surface(server->focused));
    } else {
        wlr_seat_keyboard_clear_focus(server->seat);
    }
}

static bool match_widget_toplevel(const struct spiral_config *cfg,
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
    const char *app_id = tl_app_id(tl), *title = tl_title(tl);
    if (app_id && strcasecmp(app_id, hint) == 0) return true;
    if (app_id && strstr(app_id, hint) != NULL) return true;
    if (title && strstr(title, hint) != NULL) return true;
    return false;
}

void spiral_redraw(struct spiral_server *server) {
    if (server->home_visible) server->home_dirty = true;
    if (server->settings_visible) server->settings_dirty = true;
    if (server->app_visible) server->app_dirty = true;
    if (server->locked) server->lock_dirty = true;
    else if (spiral_app_view(server)) return;
    if (!server->output_layout) return;
    struct spiral_output *out = primary_output(server);
    if (out) wlr_output_schedule_frame(out->wlr_output);
}
#define redraw spiral_redraw

static void refresh_widgets(struct spiral_server *server) {
    const char *hints[SPIRAL_MAX_WIDGETS] = {0};
    for (size_t i = 0; i < server->cfg.widget_count; i++) {
        hints[i] = server->learner.stats[i].llm_hint;
    }
    spiral_widgets_refresh(&server->widgets, &server->cfg, hints, server->learner.total_interactions);
    redraw(server);
}

static void refresh_and_rank(struct spiral_server *server) {
    refresh_widgets(server);
    spiral_learner_rank(&server->learner, &server->cfg, &server->widgets, time(NULL));
}

static int visible_count(const struct spiral_server *server) {
    int cap = spiral_normalize_max_cells(server->cfg.max_cells);
    return server->learner.ranked_count < cap ? server->learner.ranked_count : cap;
}

static void select_rank(struct spiral_server *server, int rank, bool keyboard) {
    server->selected_rank = rank;
    server->pointer_on_cell = false;
    server->active_is_keyboard = keyboard;
    redraw(server);
}

static void clear_prompt_feedback(struct spiral_server *server) {
    server->prompt_response_id = 0;
    server->prompt_feedback[0] = '\0';
}

static void set_prompt(struct spiral_server *server, bool active) {
    if (active && !visible_count(server)) return;
    if (active) clear_prompt_feedback(server);
    server->prompt_active = active;
    server->pending_g = false;
    server->pointer_on_cell = false;
    server->prompt_buf[0] = '\0';
    server->prompt_len = 0;
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    redraw(server);
}

void spiral_update_visibility(struct spiral_server *server) {
    if (server->home_buffer_node) {
        wlr_scene_node_set_enabled(&server->home_buffer_node->node,
                                   server->home_visible && !server->settings_visible && !server->app_visible);
    }
    if (server->settings_buffer_node) {
        wlr_scene_node_set_enabled(&server->settings_buffer_node->node, server->settings_visible);
    }
    if (server->app_buffer_node) {
        wlr_scene_node_set_enabled(&server->app_buffer_node->node, server->app_visible);
    }
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        bool show = (!server->home_visible && !server->settings_visible && !server->app_visible &&
                     tl == server->focused && tl->mapped);
        if (tl->scene_tree) wlr_scene_node_set_enabled(&tl->scene_tree->node, show);
    }
    wlr_scene_node_set_enabled(&server->x_popup_tree->node, spiral_app_view(server));
}
#define update_scene_visibility spiral_update_visibility

static void maybe_auto_add_apps(struct spiral_server *server, bool force) {
    if (!server->cfg.auto_add_apps) return;
    if (!force && !server->auto_add_dirty) return;
    time_t now = time(NULL);
    if (!force && server->last_auto_add_scan > 0 && difftime(now, server->last_auto_add_scan) < 5.0) {
        return;
    }
    server->auto_add_dirty = false;
    server->last_auto_add_scan = now;

    struct spiral_desktop_entry desktops[SPIRAL_APP_MAX_DESKTOP];
    size_t dcount = spiral_desktop_scan(desktops, SPIRAL_APP_MAX_DESKTOP);
    int added = spiral_learner_auto_add_apps(&server->learner, &server->cfg,
                                             desktops, dcount, now);
    if (added > 0) {
        spiral_config_save(&server->cfg, NULL);
        if (server->settings.item_count > 0) {
            spiral_settings_rebuild(&server->settings, &server->cfg);
        }
        server->home_dirty = true;
        wlr_log(WLR_INFO, "Auto-added %d app(s) to Home spiral based on usage", added);
    }
}

static void record_focus_dwell(struct spiral_server *server, struct spiral_toplevel *tl) {
    if (!tl || tl->focus_start == 0) return;
    time_t now = time(NULL);
    time_t end_ts = server->is_idle && server->idle_since > 0 ? server->idle_since : now;
    double secs = difftime(end_ts, tl->focus_start);
    tl->focus_start = 0;
    if (secs >= 1.0) {
        const char *app_id = tl_app_id(tl);
        const char *title = tl_title(tl);
        spiral_learner_record_app_dwell(&server->learner, tl->widget_idx, app_id, title, secs, now);
        server->auto_add_dirty = true;
        refresh_and_rank(server);
    }
}

static void note_user_activity(struct spiral_server *server) {
    time_t now = time(NULL);
    if (server->is_idle) {
        int idle_sec = (int)difftime(now, server->idle_since > 0 ? server->idle_since : now);
        server->is_idle = false;
        server->idle_since = 0;
        spiral_learner_record_idle(&server->learner, false, idle_sec, now);
        if (server->focused && !server->home_visible && !server->settings_visible && !server->app_visible) {
            server->focused->focus_start = now;
        }
    }
    server->last_input_ts = now;
}

static void show_home(struct spiral_server *server) {
    if (server->focused) {
        record_focus_dwell(server, server->focused);
        tl_set_activated(server->focused, false);
    }
    server->settings_visible = false;
    server->app_visible = false;
    server->app_return_to_settings = false;
    server->home_visible = true;
    server->pending_g = false;
    spiral_search_close(&server->search);
    select_rank(server, 0, false);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    spiral_restore_keyboard_focus(server);
    wlr_seat_pointer_clear_focus(server->seat);
    maybe_auto_add_apps(server, false);
    refresh_and_rank(server);
    update_scene_visibility(server);
}

static void show_settings(struct spiral_server *server) {
    if (server->focused) {
        record_focus_dwell(server, server->focused);
        tl_set_activated(server->focused, false);
    }
    server->home_visible = false;
    server->app_visible = false;
    server->prompt_active = false;
    spiral_search_close(&server->search);
    server->pending_g = false;
    server->settings_visible = true;
    server->settings_dirty = true;
    spiral_settings_rebuild(&server->settings, &server->cfg);
    if (server->settings.selected_rank >= server->settings.cell_count) {
        server->settings.selected_rank = 0;
    }
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    spiral_restore_keyboard_focus(server);
    wlr_seat_pointer_clear_focus(server->seat);
    update_scene_visibility(server);
    redraw(server);
}

void spiral_show_app(struct spiral_server *server, enum spiral_app_kind kind) {
    if (kind == SPIRAL_APP_NONE) return;
    if (server->focused) {
        record_focus_dwell(server, server->focused);
        tl_set_activated(server->focused, false);
    }
    server->home_visible = false;
    server->settings_visible = false;
    server->prompt_active = false;
    spiral_search_close(&server->search);
    server->pending_g = false;
    server->app_return_to_settings = false;
    server->app_visible = true;
    server->app_dirty = true;
    spiral_apps_open(&server->app, kind, &server->cfg, &server->widgets);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    spiral_restore_keyboard_focus(server);
    wlr_seat_pointer_clear_focus(server->seat);
    update_scene_visibility(server);
    redraw(server);
}

#define show_app spiral_show_app

static void show_wallpaper_picker(struct spiral_server *server) {
    server->home_visible = false;
    server->settings_visible = false;
    server->prompt_active = false;
    spiral_search_close(&server->search);
    server->pending_g = false;
    server->app_return_to_settings = true;
    server->app_visible = true;
    server->app_dirty = true;
    spiral_apps_open_wallpaper_picker(&server->app, &server->cfg, &server->widgets);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    spiral_restore_keyboard_focus(server);
    wlr_seat_pointer_clear_focus(server->seat);
    update_scene_visibility(server);
    redraw(server);
}

enum launch_kind { LAUNCH_ARGV, LAUNCH_OPEN, LAUNCH_SHELL };

static time_t monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

static void spawn_command(struct spiral_server *server, const char *cmd,
                          enum launch_kind kind, int widget) {
    if (!cmd || !cmd[0]) return;
    char buf[SPIRAL_STR_LONG];
    char *argv[128] = {0};
    if (kind == LAUNCH_OPEN) {
        if (*cmd == '-') return;
        argv[0] = "xdg-open";
        argv[1] = (char *)cmd;
    } else if (kind == LAUNCH_SHELL) {
        argv[0] = "/bin/sh";
        argv[1] = "-c";
        argv[2] = (char *)cmd;
    } else {
        if (strlen(cmd) >= sizeof(buf)) return;
        safe_copy(buf, sizeof(buf), cmd);
        if (!spiral_parse_argv(buf, argv, 128)) return;
    }

    /* Scope the one-shot grant to the child session or its forwarded token. */
    server->launch_session = 0;
    struct wlr_xdg_activation_token_v1 *token = wlr_xdg_activation_token_v1_create(server->activation);
    if (!token) return;
    safe_copy(server->launch_token, sizeof(server->launch_token),
              wlr_xdg_activation_token_v1_get_name(token));
    char token_env[160];
    snprintf(token_env, sizeof(token_env), "XDG_ACTIVATION_TOKEN=%s", server->launch_token);
    size_t n = 0;
    while (environ[n]) n++;
    char **env = calloc(n + 3, sizeof(*env));
    if (!env) return;
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        if (!strncmp(environ[i], "XDG_ACTIVATION_TOKEN=", 21) ||
            (!server->xwayland && !strncmp(environ[i], "DISPLAY=", 8)) ||
            !strncmp(environ[i], "XDG_SESSION_TYPE=", 17)) continue;
        env[j++] = environ[i];
    }
    env[j++] = token_env;
    env[j] = "XDG_SESSION_TYPE=wayland";
    posix_spawnattr_t attr;
    if (posix_spawnattr_init(&attr) == 0) {
        pid_t pid;
        if (!posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID) &&
            !posix_spawnp(&pid, argv[0], NULL, &attr, argv, env)) {
            server->launch_session = pid;
            server->last_launched_widget = widget;
            server->launch_deadline = monotonic_seconds() + 10;
        } else {
            wlr_log(WLR_ERROR, "Application launch failed");
        }
        posix_spawnattr_destroy(&attr);
    }
    free(env);
}

static void apply_app_result(struct spiral_server *server, struct spiral_app_result res) {
    if (res.flags & APP_RES_CONFIG_CHANGED) {
        refresh_and_rank(server);
        server->home_dirty = true;
    } else if (res.flags & APP_RES_REFRESH_SYS) {
        refresh_widgets(server);
    }
    if (res.flags & APP_RES_LOCK) spiral_lock(server);
    if (res.flags & APP_RES_NOTIFY) {
        refresh_widgets(server);
        spiral_notifications_changed(server, 0);
    }
    if ((res.flags & APP_RES_EXEC) && res.exec_cmd[0]) {
        if (server->app.kind == SPIRAL_APP_LAUNCHER) {
            const char *app_label = res.app_name[0] ? res.app_name : res.exec_cmd;
            spiral_learner_record_search_select(&server->learner,
                                                server->app.search_query, "app",
                                                res.exec_cmd, app_label, -1, time(NULL));
            server->auto_add_dirty = true;
        }
        spawn_command(server, res.exec_cmd, res.flags & APP_RES_OPEN ? LAUNCH_OPEN : LAUNCH_ARGV, -1);
    }
    if (res.flags & APP_RES_CLOSE) {
        bool back_to_settings = server->app_return_to_settings;
        server->app_return_to_settings = false;
        spiral_apps_close(&server->app);
        if (back_to_settings) show_settings(server);
        else show_home(server);
        return;
    }
    redraw(server);
}

static void apply_output_scales(struct spiral_server *server);

/* Widget indices shift when the file adds, removes or reorders widgets. */
static int remap_widget(const struct spiral_config *from, const struct spiral_config *to, int idx) {
    if (idx < 0 || (size_t)idx >= from->widget_count) return -1;
    for (size_t i = 0; i < to->widget_count; i++) {
        if (!strcmp(from->widgets[idx].id, to->widgets[i].id)) return (int)i;
    }
    return -1;
}

static void toast_bad_keymap(struct spiral_server *server) {
    spiral_toast_message(server, "Keyboard config invalid", "Using the default keymap.", true);
}

/* Apply the [input] keymap and key repeat settings to one keyboard.
 * Returns false if a fallback keymap had to be used. */
static bool configure_keyboard(struct spiral_server *server, struct wlr_keyboard *wlr_kb) {
    bool fell_back = false;
    struct xkb_keymap *keymap = spiral_input_compile_keymap(&server->cfg.input, &fell_back);
    if (keymap) {
        wlr_keyboard_set_keymap(wlr_kb, keymap);
        xkb_keymap_unref(keymap);
    }
    if (!keymap || fell_back) {
        wlr_log(WLR_ERROR, "Invalid [input] keyboard settings; using the default keymap");
    }
    wlr_keyboard_set_repeat_info(wlr_kb, server->cfg.input.repeat_rate,
                                 server->cfg.input.repeat_delay);
    return keymap && !fell_back;
}

/* Re-read the config file and apply it to the running session. */
static void reload_config(struct spiral_server *server) {
    struct spiral_config *next = calloc(1, sizeof(*next));
    if (!next) return;
    spiral_config_init_defaults(next);
    if (!spiral_config_load(next, server->cfg.config_path)) {
        wlr_log(WLR_ERROR, "Could not read %s; config unchanged", server->cfg.config_path);
        spiral_toast_message(server, "Reload failed", "Could not read the config file.", true);
        free(next);
        return;
    }
    if (server->max_cells_override > 0) {
        next->max_cells = spiral_normalize_max_cells(server->max_cells_override);
    }

    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        tl->widget_idx = remap_widget(&server->cfg, next, tl->widget_idx);
    }
    server->last_launched_widget = remap_widget(&server->cfg, next, server->last_launched_widget);
    server->cfg = *next;
    free(next);

    bool keymap_ok = true;
    struct spiral_keyboard *kb;
    wl_list_for_each(kb, &server->keyboards, link) {
        if (!configure_keyboard(server, kb->wlr_keyboard)) keymap_ok = false;
    }

    /* Edits, searches and selections may point at things that are gone. */
    clear_prompt_feedback(server);
    server->prompt_active = false;
    server->pending_g = false;
    server->pointer_on_cell = false;
    server->selected_rank = 0;
    spiral_search_close(&server->search);
    bool auto_save = server->settings.auto_save;
    spiral_settings_init(&server->settings, &server->cfg);
    server->settings.auto_save = auto_save;

    spiral_llm_update_config(&server->llm, &server->cfg.llm);
    spiral_learner_sync_widgets(&server->learner, &server->cfg);
    apply_output_scales(server);
    server->auto_add_dirty = true;
    refresh_and_rank(server);
    if (server->app_visible) {
        spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        server->app.selected_rank = 0;
    }
    server->home_dirty = true;
    server->settings_dirty = server->settings_visible;
    server->app_dirty = server->app_visible;
    redraw(server);
    wlr_log(WLR_INFO, "Reloaded %s", server->cfg.config_path);
    if (keymap_ok) spiral_toast_message(server, "Config reloaded", "", false);
    else toast_bad_keymap(server);
}

static void apply_settings_changes(struct spiral_server *server, unsigned chg) {
    if (chg & SETTINGS_CHG_LLM) {
        clear_prompt_feedback(server);
        spiral_llm_update_config(&server->llm, &server->cfg.llm);
    }
    if (chg & SETTINGS_CHG_WIDGETS) {
        if (server->settings.removed_widget_id[0]) {
            if (strncmp(server->settings.removed_widget_id, "auto_", 5) == 0) {
                spiral_learner_ignore_auto(&server->learner, server->settings.removed_widget_id);
            }
            server->settings.removed_widget_id[0] = '\0';
        }
        spiral_learner_sync_widgets(&server->learner, &server->cfg);
    }
    if (chg & SETTINGS_CHG_CONFIG) {
        apply_output_scales(server);
        server->auto_add_dirty = true;
        if (server->selected_rank >= server->cfg.max_cells) {
            server->selected_rank = 0;
        }
        refresh_and_rank(server);
        server->home_dirty = true;
    }
    if (chg & SETTINGS_CHG_SYNC_NOW) {
        if (server->cfg.llm.provider != LLM_PROVIDER_NONE) {
            spiral_llm_request_sync(&server->llm, &server->cfg, &server->learner,
                                    &server->widgets, NULL);
            server->last_llm_sync = time(NULL);
        }
    }
    if (chg & SETTINGS_CHG_PICK_WALLPAPER) {
        show_wallpaper_picker(server);
        return;
    }
    if (chg & SETTINGS_CHG_CLOSE) {
        show_home(server);
        return;
    }
    redraw(server);
}

void spiral_fit_toplevel(struct spiral_server *server, struct spiral_toplevel *tl) {
    struct spiral_output *out = primary_output(server);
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
#define fit_toplevel_to_output spiral_fit_toplevel

void spiral_focus_toplevel(struct spiral_server *server, struct spiral_toplevel *tl) {
    if (!tl || !tl->mapped || server->locked) return;

    if (server->focused && server->focused != tl) {
        record_focus_dwell(server, server->focused);
        tl_set_activated(server->focused, false);
    }

    server->focused = tl;
    server->home_visible = false;
    server->settings_visible = false;
    server->app_visible = false;
    server->prompt_active = false;
    tl->focus_start = time(NULL);
    spiral_learner_record_focus(&server->learner, tl->widget_idx,
                                tl_app_id(tl), tl_title(tl), tl->focus_start);
    server->auto_add_dirty = true;

    fit_toplevel_to_output(server, tl);
    tl_set_activated(tl, true);
    wlr_scene_node_raise_to_top(&tl->scene_tree->node);
    update_scene_visibility(server);
    spiral_restore_keyboard_focus(server);
    redraw(server);
}
#define focus_toplevel spiral_focus_toplevel

static void activate_widget_cell(struct spiral_server *server, int widget_idx) {
    if (widget_idx < 0 || (size_t)widget_idx >= server->cfg.widget_count) return;
    time_t now = time(NULL);
    spiral_learner_record_click(&server->learner, (size_t)widget_idx, now);

    const struct spiral_widget_def *w = &server->cfg.widgets[widget_idx];
    if (w->kind == WIDGET_AI) {
        set_prompt(server, true);
        return;
    }
    if (w->kind == WIDGET_SETTINGS) {
        show_settings(server);
        return;
    }
    enum spiral_app_kind app_kind = spiral_app_kind_for_widget(w->kind);
    if (app_kind != SPIRAL_APP_NONE) {
        show_app(server, app_kind);
        return;
    }

    /* Focus already-running window for this widget if present */
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        if (tl->mapped && match_widget_toplevel(&server->cfg, widget_idx, tl)) {
            focus_toplevel(server, tl);
            refresh_and_rank(server);
            return;
        }
    }

    if (!w->app_cmd[0]) {
        wlr_log(WLR_INFO, "No app_cmd set for %s", w->title);
        return;
    }
    bool custom = w->kind == WIDGET_CUSTOM && !w->auto_added;
    spawn_command(server, w->app_cmd, custom ? LAUNCH_SHELL : LAUNCH_ARGV, widget_idx);
}

/* Show buf at logical size w x h, creating the node on first use. */
void spiral_set_scene_buffer(struct spiral_server *server, struct wlr_scene_buffer **node,
                             struct wlr_scene_tree *tree, struct wlr_buffer *buf,
                             int x, int y, int w, int h) {
    if (!buf) return;
    if (!*node) *node = wlr_scene_buffer_create(tree, buf);
    else wlr_scene_buffer_set_buffer(*node, buf);
    if (*node) {
        wlr_scene_buffer_set_dest_size(*node, w, h);
        wlr_scene_node_set_position(&(*node)->node, x, y);
    }
    wlr_buffer_drop(buf);
}

static void render_buffers_if_dirty(struct spiral_server *server) {
    struct spiral_output *out = primary_output(server);
    if (!out || out->width <= 0 || out->height <= 0) return;
    spiral_render_set_scale(out->wlr_output->scale);
    spiral_lock_render(server);

    if (server->home_dirty && server->home_visible) {
        struct wlr_buffer *buf = NULL;
        if (server->search.active) {
            spiral_search_compute_layout(&server->search, &server->cfg, out->width, out->height);
            server->layout = server->search.layout;
            struct spiral_screen_spec screen;
            spiral_search_build_screen(&server->search, &screen);
            buf = spiral_render_screen_buffer(out->width, out->height,
                                              &server->cfg, &server->search.layout, &screen);
        } else {
            spiral_layout_ui(&server->layout, visible_count(server), out->width, out->height,
                             server->cfg.cell_size, server->cfg.cell_shrink, server->cfg.cell_gap);

            struct spiral_render_state rs;
            memset(&rs, 0, sizeof(rs));
            rs.cfg = &server->cfg;
            rs.layout = &server->layout;
            rs.learner = &server->learner;
            rs.widgets = &server->widgets;
            rs.active_rank = server->prompt_active ? 0 : server->selected_rank;
            rs.active_is_keyboard = !server->prompt_active && server->active_is_keyboard;
            rs.prompt_text = server->prompt_active ? server->prompt_buf : NULL;
            rs.prompt_feedback = server->prompt_feedback[0] ? server->prompt_feedback : NULL;
            rs.llm_busy = spiral_llm_is_busy(&server->llm);

            struct spiral_toplevel *tl;
            wl_list_for_each(tl, &server->toplevels, link) {
                if (!tl->mapped) continue;
                for (size_t i = 0; i < server->cfg.widget_count; i++) {
                    if (match_widget_toplevel(&server->cfg, (int)i, tl)) {
                        rs.running_flags[i] = true;
                    }
                }
            }

            buf = spiral_render_home(&rs);
        }
        spiral_set_scene_buffer(server, &server->home_buffer_node, server->overlay_tree, buf,
                                0, 0, out->width, out->height);
        server->home_dirty = false;
    }

    if (server->settings_dirty && server->settings_visible) {
        struct wlr_buffer *buf = spiral_render_settings(out->width, out->height,
                                                        &server->cfg, &server->settings);
        spiral_set_scene_buffer(server, &server->settings_buffer_node, server->overlay_tree, buf,
                                0, 0, out->width, out->height);
        server->settings_dirty = false;
    }

    if (server->app_dirty && server->app_visible) {
        spiral_apps_compute_layout(&server->app, &server->cfg, out->width, out->height);
        struct spiral_screen_spec screen;
        spiral_apps_build_screen(&server->app, &screen);
        struct wlr_buffer *buf = spiral_render_screen_buffer(
            out->width, out->height, &server->cfg, &server->app.layout, &screen);
        spiral_set_scene_buffer(server, &server->app_buffer_node, server->overlay_tree, buf,
                                0, 0, out->width, out->height);
        server->app_dirty = false;
    }
}

/* Client surface under the pointer: windows, popups and layer surfaces.
 * Spiral's own buffers are not surfaces, so they shield what is behind them. */
static struct wlr_surface *surface_under_cursor(struct spiral_server *server,
                                                double *sx, double *sy) {
    struct wlr_scene_node *node = wlr_scene_node_at(
        &server->scene->tree.node, server->cursor->x, server->cursor->y, sx, sy);
    if (!node || node->type != WLR_SCENE_NODE_BUFFER) return NULL;
    struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(
        wlr_scene_buffer_from_node(node));
    return ss ? ss->surface : NULL;
}

static void process_cursor_motion(struct spiral_server *server, uint32_t time_msec) {
    if (server->locked) return;
    wlr_scene_node_set_position(&server->drag_tree->node, server->cursor->x, server->cursor->y);
    double sx = 0, sy = 0;
    struct wlr_surface *surface = surface_under_cursor(server, &sx, &sy);
    if (surface) {
        wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
        wlr_seat_pointer_notify_motion(server->seat, time_msec, sx, sy);
        return;
    }
    if (server->seat->pointer_state.focused_surface) {
        wlr_seat_pointer_notify_clear_focus(server->seat);
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    }

    if (server->app_visible) {
        struct spiral_app_state *app = &server->app;
        if (app->input_mode != AINPUT_NONE) return;
        int rank = spiral_hit_test(&app->layout, server->cursor->x, server->cursor->y);
        if (rank >= app->cell_count) rank = -1;
        if (rank >= 0 && (rank != app->selected_rank || app->active_is_keyboard)) {
            app->selected_rank = rank;
            app->pointer_on_cell = true;
            app->active_is_keyboard = false;
            redraw(server);
        } else if (rank < 0 && app->pointer_on_cell && !app->active_is_keyboard) {
            app->selected_rank = 0;
            app->pointer_on_cell = false;
            redraw(server);
        }
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, rank >= 0 ? "pointer" : "default");
        return;
    }

    if (server->settings_visible) {
        struct spiral_settings *st = &server->settings;
        if (st->search_active || st->editing) return;
        double x = server->cursor->x, y = server->cursor->y;
        int rank = spiral_hit_test(&st->layout, x, y);
        if (rank >= st->cell_count) rank = -1;
        if (rank >= 0 && (rank != st->selected_rank || st->active_is_keyboard)) {
            st->selected_rank = rank;
            st->pointer_on_cell = true;
            st->active_is_keyboard = false;
            redraw(server);
        } else if (rank < 0 && st->pointer_on_cell && !st->active_is_keyboard) {
            st->selected_rank = 0;
            st->pointer_on_cell = false;
            redraw(server);
        }
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, rank >= 0 ? "pointer" : "default");
        return;
    }

    if (server->home_visible) {
        double x = server->cursor->x, y = server->cursor->y;
        if (server->prompt_active) return;
        int rank = spiral_hit_test(&server->layout, x, y);
        if (rank >= visible_count(server)) rank = -1;
        if (rank >= 0 && (rank != server->selected_rank || server->active_is_keyboard))
            select_rank(server, rank, false);
        if (rank < 0 && server->pointer_on_cell && !server->active_is_keyboard) {
            server->selected_rank = 0;
            redraw(server);
        }
        server->pointer_on_cell = rank >= 0;
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, rank >= 0 ? "pointer" : "default");
        return;
    }

    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
}

static void handle_cursor_motion(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_motion);
    struct wlr_pointer_motion_event *ev = data;
    note_user_activity(server);
    wlr_cursor_move(server->cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
    process_cursor_motion(server, ev->time_msec);
}

static void handle_cursor_motion_absolute(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_motion_absolute);
    struct wlr_pointer_motion_absolute_event *ev = data;
    note_user_activity(server);
    wlr_cursor_warp_absolute(server->cursor, &ev->pointer->base, ev->x, ev->y);
    process_cursor_motion(server, ev->time_msec);
}

static void set_max_cells(struct spiral_server *server, int next) {
    next = spiral_normalize_max_cells(next);
    if (next != server->cfg.max_cells) {
        server->cfg.max_cells = next;
        if (server->selected_rank >= next) server->selected_rank = 0;
        server->pointer_on_cell = false;
        spiral_layout_ui(&server->layout, visible_count(server),
                         server->layout.output_w, server->layout.output_h,
                         server->cfg.cell_size, server->cfg.cell_shrink, server->cfg.cell_gap);
        redraw(server);
    }
}

static void change_max_cells(struct spiral_server *server, int delta) {
    int next = spiral_step_max_cells(server->cfg.max_cells, delta);
    set_max_cells(server, next);
}

static void adjust_priority(struct spiral_server *server, int idx, bool pin) {
    if (pin) spiral_learner_toggle_pin(&server->learner, idx, time(NULL));
    else spiral_learner_demote(&server->learner, idx, time(NULL));
    refresh_and_rank(server);
    /* Follow the widget while it remains visible. */
    int next = 0;
    for (int i = 0; i < visible_count(server); i++) {
        if (server->learner.ordered_indices[i] == idx) next = i;
    }
    select_rank(server, next, server->active_is_keyboard);
}

static void apply_prompt(struct spiral_server *server) {
    if (!server->prompt_len) return;
    spiral_learner_apply_prompt(&server->learner, &server->cfg, server->prompt_buf, time(NULL));
    server->prompt_response_id = spiral_llm_request_sync(&server->llm, &server->cfg,
                                                        &server->learner, &server->widgets,
                                                        server->prompt_buf);
    const char *feedback = "Local ranking updated";
    if (server->prompt_response_id) feedback = "Thinking…";
    else if (server->cfg.llm.provider != LLM_PROVIDER_NONE) feedback = "AI service unavailable";
    safe_copy(server->prompt_feedback, sizeof(server->prompt_feedback), feedback);
    server->last_llm_sync = time(NULL);
    set_prompt(server, false);
    select_rank(server, 0, false);
    refresh_and_rank(server);
}

static void activate_search_rank(struct spiral_server *server, int rank) {
    struct spiral_universal_search *us = &server->search;
    if (!us->active || rank < 0 || rank >= us->cell_count) return;
    if (rank == 0) {
        us->typing = true;
        redraw(server);
        return;
    }
    struct spiral_search_item item = us->cells[rank];
    const char *kind_str = "other";
    int widget_idx = -1;
    const char *boost_key = item.target;
    switch (item.kind) {
    case USEARCH_WIDGET:
        kind_str = "widget";
        widget_idx = item.value;
        if (widget_idx >= 0 && (size_t)widget_idx < server->cfg.widget_count) {
            boost_key = server->cfg.widgets[widget_idx].id;
        }
        break;
    case USEARCH_APP:      kind_str = "app"; break;
    case USEARCH_SETTING:  kind_str = "setting"; break;
    case USEARCH_NOTE:     kind_str = "note"; break;
    case USEARCH_BOOKMARK: kind_str = "bookmark"; break;
    case USEARCH_FILE:     kind_str = "file"; break;
    default:               break;
    }
    spiral_learner_record_search_select(&server->learner, us->query, kind_str,
                                        boost_key, item.title, widget_idx, time(NULL));
    spiral_search_close(us);
    switch (item.kind) {
    case USEARCH_WIDGET:
        activate_widget_cell(server, item.value);
        break;
    case USEARCH_APP:
        if (item.target[0]) {
            server->auto_add_dirty = true;
            spawn_command(server, item.target, LAUNCH_ARGV, -1);
        }
        break;
    case USEARCH_SETTING:
        show_settings(server);
        spiral_settings_set_search(&server->settings, &server->cfg, item.target);
        server->settings.search_active = false;
        if (server->settings.cell_count > 1) {
            server->settings.selected_rank = 1;
            server->settings.active_is_keyboard = true;
        }
        redraw(server);
        break;
    case USEARCH_NOTE:
        show_app(server, SPIRAL_APP_NOTES);
        if (item.target[0]) {
            spiral_apps_begin_search(&server->app);
            spiral_apps_input_append(&server->app, &server->cfg, &server->widgets, item.target);
            server->app.input_mode = AINPUT_NONE;
            if (server->app.cell_count > 1) {
                server->app.selected_rank = 1;
                server->app.active_is_keyboard = true;
            }
        }
        redraw(server);
        break;
    case USEARCH_BOOKMARK:
        if (item.target[0]) {
            spawn_command(server, item.target, LAUNCH_OPEN, -1);
        }
        break;
    case USEARCH_FILE:
        if (item.is_dir) {
            show_app(server, SPIRAL_APP_FILES);
            if (item.target[0]) {
                snprintf(server->app.files_cwd, sizeof(server->app.files_cwd), "%s", item.target);
                spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
            }
            redraw(server);
        } else if (item.target[0]) {
            spawn_command(server, item.target, LAUNCH_OPEN, -1);
        }
        break;
    default:
        break;
    }
}

static bool handle_spiral_nav_key(const struct spiral_layout *layout,
                                  int count, int rank, bool *pending_g,
                                  uint32_t mods, xkb_keysym_t sym, bool vim_keys,
                                  int *out_rank);

static void handle_search_key(struct spiral_server *server, uint32_t mods, xkb_keysym_t sym) {
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool super = (mods & WLR_MODIFIER_LOGO) != 0;
    struct spiral_universal_search *us = &server->search;

    if (us->typing) {
        server->pending_g = false;
        if (sym == XKB_KEY_Escape) {
            spiral_search_close(us);
            redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            if (us->selected_rank > 0 && us->selected_rank < us->cell_count) {
                activate_search_rank(server, us->selected_rank);
            } else {
                us->typing = true;
                redraw(server);
            }
        } else if (ctrl && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
            us->selected_rank = 0;
            us->active_is_keyboard = false;
            us->typing = true;
            redraw(server);
        } else if (ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
            int next = spiral_step_rank(us->cell_count, us->selected_rank, +1);
            if (next >= 0) {
                us->selected_rank = next;
                us->active_is_keyboard = (next > 0);
            }
            redraw(server);
        } else if (sym == XKB_KEY_Down || sym == XKB_KEY_Up ||
                   sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
            int dr = (sym == XKB_KEY_Down) - (sym == XKB_KEY_Up);
            int dc = (sym == XKB_KEY_Right) - (sym == XKB_KEY_Left);
            us->typing = false;
            int next = spiral_move_rank(&us->layout, us->cell_count, us->selected_rank, dr, dc);
            if (next >= 0) {
                us->selected_rank = next;
                us->active_is_keyboard = true;
            }
            redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_search_backspace(us, &server->cfg, &server->settings);
            redraw(server);
        } else if (!ctrl && !alt && !super) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_search_append(us, &server->cfg, &server->settings, bytes);
                redraw(server);
            }
        }
        return;
    }

    if (ctrl && !alt && !super && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
        us->typing = true;
        us->selected_rank = 0;
        us->active_is_keyboard = false;
        redraw(server);
        return;
    }

    int next_rank = us->selected_rank;
    if (handle_spiral_nav_key(&us->layout, us->cell_count, us->selected_rank,
                              &server->pending_g, mods, sym, server->cfg.vim_keys, &next_rank)) {
        if (next_rank != us->selected_rank) {
            us->selected_rank = next_rank;
            us->pointer_on_cell = false;
            us->active_is_keyboard = true;
            redraw(server);
        }
        return;
    }
    if (sym == XKB_KEY_Escape) {
        spiral_search_close(us);
        redraw(server);
        return;
    }
    if (sym == XKB_KEY_slash && !ctrl && !alt && !super) {
        us->typing = true;
        redraw(server);
        return;
    }
    if (sym == XKB_KEY_question && !ctrl && !alt && !super) {
        spiral_search_close(us);
        set_prompt(server, true);
        return;
    }
    if (sym == XKB_KEY_Home) {
        us->selected_rank = 0;
        us->active_is_keyboard = false;
        redraw(server);
        return;
    }
    if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
        int target = (int)(sym - XKB_KEY_1);
        if (target < us->cell_count) activate_search_rank(server, target);
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
        (!ctrl && !alt && !super && sym == XKB_KEY_space)) {
        activate_search_rank(server, us->selected_rank);
        return;
    }
}

static void handle_cursor_button(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_button);
    struct wlr_pointer_button_event *ev = data;
    if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED) server->launch_session = 0;
    note_user_activity(server);

    bool pressed = ev->state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (server->locked) {
        /* Finish a press from before the lock. No surface has focus, so no client sees it. */
        if (!pressed && server->seat->pointer_state.button_count > 0)
            wlr_seat_pointer_notify_button(server->seat, ev->time_msec, ev->button, ev->state);
        return;
    }
    if (pressed && spiral_toast_click(server, server->cursor->x, server->cursor->y)) return;

    double sx = 0, sy = 0;
    struct wlr_surface *surface = surface_under_cursor(server, &sx, &sy);
    if (pressed) {
        /* Clicking an on-demand layer surface gives it the keyboard. */
        struct spiral_layer *l, *clicked = NULL;
        struct wlr_surface *root = surface ? wlr_surface_get_root_surface(surface) : NULL;
        wl_list_for_each(l, &server->layers, link) {
            if (l->layer_surface->surface == root && l->layer_surface->current.keyboard_interactive)
                clicked = l;
        }
        if (clicked != server->layer_focus &&
            !(server->layer_focus && spiral_layer_takes_keyboard(server->layer_focus))) {
            server->layer_focus = clicked;
            spiral_restore_keyboard_focus(server);
        }
    }
    /* A release follows its press to the client even if the pointer moved off. */
    if (surface || (!pressed && server->seat->pointer_state.button_count > 0)) {
        wlr_seat_pointer_notify_button(server->seat, ev->time_msec, ev->button, ev->state);
        return;
    }

    if (server->app_visible) {
        if (ev->state != WL_POINTER_BUTTON_STATE_PRESSED) return;
        struct spiral_app_state *app = &server->app;
        int rank = spiral_hit_test(&app->layout, server->cursor->x, server->cursor->y);
        if (rank >= app->cell_count) rank = -1;

        if (app->input_mode == AINPUT_SEARCH) {
            if (ev->button == BTN_LEFT) {
                if (rank > 0) {
                    app->input_mode = AINPUT_NONE;
                    app->selected_rank = rank;
                    app->pointer_on_cell = true;
                    apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, rank));
                } else if (rank == 0) {
                    app->input_mode = AINPUT_NONE;
                    if (app->cell_count > 1) app->selected_rank = 1;
                    redraw(server);
                } else {
                    spiral_apps_clear_search(app, &server->cfg, &server->widgets);
                    redraw(server);
                }
            }
            return;
        }
        if (app->input_mode != AINPUT_NONE) {
            if (ev->button == BTN_LEFT) {
                if (rank == 0) apply_app_result(server, spiral_apps_commit_input(app, &server->cfg, &server->widgets));
                else {
                    spiral_apps_cancel_input(app);
                    redraw(server);
                }
            }
            return;
        }
        if (rank < 0) {
            if (ev->button == BTN_LEFT) {
                apply_app_result(server, spiral_apps_back(app, &server->cfg, &server->widgets));
            }
            return;
        }
        app->selected_rank = rank;
        app->pointer_on_cell = true;
        app->active_is_keyboard = false;
        if (ev->button == BTN_LEFT) {
            apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, rank));
        } else if (ev->button == BTN_RIGHT || ev->button == BTN_MIDDLE) {
            apply_app_result(server, spiral_apps_secondary_rank(
                app, &server->cfg, &server->widgets, rank, ev->button == BTN_MIDDLE));
        }
        return;
    }

    if (server->settings_visible) {
        if (ev->state != WL_POINTER_BUTTON_STATE_PRESSED) return;
        struct spiral_settings *st = &server->settings;
        int rank = spiral_hit_test(&st->layout, server->cursor->x, server->cursor->y);
        if (rank >= st->cell_count) rank = -1;

        if (st->editing) {
            if (ev->button == BTN_LEFT) {
                if (rank == 0) apply_settings_changes(server, spiral_settings_commit_edit(st, &server->cfg));
                else {
                    spiral_settings_cancel_edit(st);
                    redraw(server);
                }
            }
            return;
        }
        if (st->search_active) {
            if (ev->button == BTN_LEFT) {
                if (rank > 0) {
                    st->search_active = false;
                    st->selected_rank = rank;
                    st->pointer_on_cell = true;
                    apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, rank));
                } else if (rank == 0) {
                    st->search_active = false;
                    if (st->cell_count > 1) st->selected_rank = 1;
                    redraw(server);
                } else {
                    spiral_settings_clear_search(st, &server->cfg);
                    redraw(server);
                }
            }
            return;
        }
        if (rank < 0) {
            if (ev->button == BTN_LEFT) {
                apply_settings_changes(server, spiral_settings_back(st, &server->cfg));
            }
            return;
        }
        st->selected_rank = rank;
        st->pointer_on_cell = true;
        st->active_is_keyboard = false;
        if (ev->button == BTN_LEFT) {
            apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, rank));
        } else if (ev->button == BTN_RIGHT || ev->button == BTN_MIDDLE) {
            apply_settings_changes(server, spiral_settings_step_rank(
                st, &server->cfg, rank, ev->button == BTN_RIGHT ? +1 : -1));
        }
        return;
    }

    if (server->home_visible) {
        if (ev->state != WL_POINTER_BUTTON_STATE_PRESSED) return;
        double x = server->cursor->x, y = server->cursor->y;
        int rank = spiral_hit_test(&server->layout, x, y);
        if (server->prompt_active) {
            if (ev->button == BTN_LEFT) {
                if (rank == 0) apply_prompt(server);
                else set_prompt(server, false);
            }
            return;
        }
        if (server->search.active) {
            if (ev->button == BTN_LEFT) {
                if (rank > 0 && rank < server->search.cell_count) {
                    activate_search_rank(server, rank);
                } else if (rank == 0) {
                    server->search.typing = true;
                    redraw(server);
                } else {
                    spiral_search_close(&server->search);
                    redraw(server);
                }
            }
            return;
        }
        if (server->prompt_feedback[0] && ev->button == BTN_LEFT && rank <= 0) {
            if (rank == 0) set_prompt(server, true);
            else {
                clear_prompt_feedback(server);
                redraw(server);
            }
            return;
        }
        if (rank < 0 || rank >= visible_count(server)) return;
        int idx = server->learner.ordered_indices[rank];
        select_rank(server, rank, false);
        server->pointer_on_cell = true;
        if (ev->button == BTN_LEFT) activate_widget_cell(server, idx);
        else if (ev->button == BTN_RIGHT || ev->button == BTN_MIDDLE)
            adjust_priority(server, idx, ev->button == BTN_RIGHT);
        return;
    }
}

static void handle_cursor_axis(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_axis);
    struct wlr_pointer_axis_event *ev = data;
    note_user_activity(server);
    if (server->locked) return;
    double sx = 0, sy = 0;
    if (surface_under_cursor(server, &sx, &sy)) {
        wlr_seat_pointer_notify_axis(server->seat, ev->time_msec, ev->orientation,
                                     ev->delta, ev->delta_discrete, ev->source,
                                     ev->relative_direction);
    }
}

static void handle_cursor_frame(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_frame);
    (void)data;
    wlr_seat_pointer_notify_frame(server->seat);
}

static void cycle_toplevel(struct spiral_server *server) {
    if (wl_list_empty(&server->toplevels)) return;
    struct wl_list *head = &server->toplevels;
    struct wl_list *start = server->focused ? &server->focused->link : head;
    struct wl_list *node = start;
    do {
        node = node->next;
        if (node == head) continue;
        struct spiral_toplevel *tl = wl_container_of(node, tl, link);
        if (tl->mapped) {
            focus_toplevel(server, tl);
            return;
        }
    } while (node != start);
}

static void handle_prompt_key(struct spiral_server *server, xkb_keysym_t sym) {
    if (sym == XKB_KEY_Escape) {
        set_prompt(server, false);
    } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        apply_prompt(server);
    } else if (sym == XKB_KEY_BackSpace) {
        if (!server->prompt_len) return;
        do {
            server->prompt_len--;
        } while (server->prompt_len && (server->prompt_buf[server->prompt_len] & 0xc0) == 0x80);
        server->prompt_buf[server->prompt_len] = '\0';
        redraw(server);
    } else {
        char bytes[8];
        int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
        if (len <= 0 || (unsigned char)bytes[0] < 32 || bytes[0] == 127) return;
        if (server->prompt_len + len >= sizeof(server->prompt_buf)) return;
        memcpy(server->prompt_buf + server->prompt_len, bytes, len + 1);
        server->prompt_len += len;
        redraw(server);
    }
}

static bool handle_spiral_nav_key(const struct spiral_layout *layout,
                                  int count, int rank, bool *pending_g,
                                  uint32_t mods, xkb_keysym_t sym, bool vim_keys,
                                  int *out_rank) {
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool super = (mods & WLR_MODIFIER_LOGO) != 0;
    bool shift = (mods & WLR_MODIFIER_SHIFT) != 0;
    bool plain = !ctrl && !alt && !super && !shift;
    bool no_meta = !ctrl && !alt && !super;

    if (vim_keys && plain && sym == XKB_KEY_g) {
        if (*pending_g) {
            *pending_g = false;
            if (count > 0) *out_rank = 0;
        } else {
            *pending_g = true;
            *out_rank = rank;
        }
        return true;
    }

    *pending_g = false;

    /* Ctrl+n / Ctrl+p or Tab / Shift+Tab: step along 'e' spiral order */
    if (ctrl && !alt && !super && (sym == XKB_KEY_n || sym == XKB_KEY_N ||
                                   sym == XKB_KEY_p || sym == XKB_KEY_P)) {
        int step = (sym == XKB_KEY_n || sym == XKB_KEY_N) ? 1 : -1;
        if (count > 0) *out_rank = spiral_step_rank(count, rank, step);
        return true;
    }
    if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) {
        int step = (shift || sym == XKB_KEY_ISO_Left_Tab) ? -1 : 1;
        if (count > 0) *out_rank = spiral_step_rank(count, rank, step);
        return true;
    }

    /* Spatial arrow keys, plus opt-in vim h/j/k/l */
    int dr = (sym == XKB_KEY_Down) - (sym == XKB_KEY_Up);
    int dc = (sym == XKB_KEY_Right) - (sym == XKB_KEY_Left);
    if (vim_keys && plain) {
        if (sym == XKB_KEY_j) dr = 1;
        else if (sym == XKB_KEY_k) dr = -1;
        else if (sym == XKB_KEY_l) dc = 1;
        else if (sym == XKB_KEY_h) dc = -1;
    }
    if (dr || dc) {
        int next = spiral_move_rank(layout, count, rank, dr, dc);
        *out_rank = next >= 0 ? next : rank;
        return true;
    }

    if (!vim_keys) return false;

    /* Vim row edges (0 / ^ / $) and outermost cell (G) */
    if (no_meta && (sym == XKB_KEY_0 || sym == XKB_KEY_asciicircum)) {
        int next = spiral_row_edge_rank(layout, count, rank, -1);
        *out_rank = next >= 0 ? next : rank;
        return true;
    }
    if (no_meta && sym == XKB_KEY_dollar) {
        int next = spiral_row_edge_rank(layout, count, rank, +1);
        *out_rank = next >= 0 ? next : rank;
        return true;
    }
    if (no_meta && shift && (sym == XKB_KEY_G || sym == XKB_KEY_g)) {
        if (count > 0) *out_rank = count - 1;
        return true;
    }

    return false;
}

static void handle_settings_key(struct spiral_server *server, uint32_t mods, xkb_keysym_t sym) {
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    struct spiral_settings *st = &server->settings;

    if (ctrl && (sym == XKB_KEY_s || sym == XKB_KEY_S)) {
        server->pending_g = false;
        apply_settings_changes(server, spiral_settings_save(st, &server->cfg));
        return;
    }

    if (st->editing) {
        server->pending_g = false;
        if (sym == XKB_KEY_Escape) {
            spiral_settings_cancel_edit(st);
            redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            apply_settings_changes(server, spiral_settings_commit_edit(st, &server->cfg));
        } else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
            spiral_settings_step_edit(st, &server->cfg, sym == XKB_KEY_Right ? +1 : -1);
            redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_settings_edit_backspace(st);
            redraw(server);
        } else if (!ctrl) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_settings_edit_append(st, bytes);
                redraw(server);
            }
        }
        return;
    }

    if (st->search_active) {
        server->pending_g = false;
        if (sym == XKB_KEY_Escape) {
            spiral_settings_clear_search(st, &server->cfg);
            redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            if (st->selected_rank > 0 && st->selected_rank < st->cell_count) {
                st->search_active = false;
                apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, st->selected_rank));
            } else {
                st->search_active = true;
                redraw(server);
            }
        } else if (ctrl && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
            st->selected_rank = 0;
            st->active_is_keyboard = false;
            st->search_active = true;
            redraw(server);
        } else if (ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
            int next = spiral_step_rank(st->cell_count, st->selected_rank, +1);
            if (next >= 0) {
                st->selected_rank = next;
                st->active_is_keyboard = (next > 0);
            }
            redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_settings_search_backspace(st, &server->cfg);
            redraw(server);
        } else if (sym == XKB_KEY_Down || sym == XKB_KEY_Up ||
                   sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
            int dr = (sym == XKB_KEY_Down) - (sym == XKB_KEY_Up);
            int dc = (sym == XKB_KEY_Right) - (sym == XKB_KEY_Left);
            st->search_active = false;
            int next = spiral_move_rank(&st->layout, st->cell_count, st->selected_rank, dr, dc);
            if (next >= 0) {
                st->selected_rank = next;
                st->active_is_keyboard = true;
            }
            redraw(server);
        } else if (!ctrl) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_settings_search_append(st, &server->cfg, bytes);
                redraw(server);
            }
        }
        return;
    }

    if (ctrl && !(mods & (WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO)) &&
        st->search_query[0] != '\0' && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
        st->search_active = true;
        st->selected_rank = 0;
        st->active_is_keyboard = false;
        redraw(server);
        return;
    }

    int count = st->cell_count;
    int rank = st->selected_rank;
    int next_rank = rank;

    if (handle_spiral_nav_key(&st->layout, count, rank, &server->pending_g, mods, sym, server->cfg.vim_keys, &next_rank)) {
        if (next_rank != rank) {
            st->selected_rank = next_rank;
            st->pointer_on_cell = false;
            st->active_is_keyboard = true;
            redraw(server);
        }
        return;
    }

    if (sym == XKB_KEY_slash) {
        spiral_settings_begin_search(st);
        redraw(server);
        return;
    }
    if (sym == XKB_KEY_Escape || sym == XKB_KEY_BackSpace) {
        apply_settings_changes(server, spiral_settings_back(st, &server->cfg));
        return;
    }
    if (sym == XKB_KEY_Home) {
        st->selected_rank = 0;
        st->pointer_on_cell = false;
        st->active_is_keyboard = false;
        redraw(server);
        return;
    }
    if (sym == XKB_KEY_plus || sym == XKB_KEY_equal || sym == XKB_KEY_bracketright) {
        apply_settings_changes(server, spiral_settings_step_rank(st, &server->cfg, rank, +1));
        return;
    }
    if (sym == XKB_KEY_minus || sym == XKB_KEY_underscore || sym == XKB_KEY_bracketleft) {
        apply_settings_changes(server, spiral_settings_step_rank(st, &server->cfg, rank, -1));
        return;
    }
    if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
        int target = (int)(sym - XKB_KEY_1);
        if (target < count) {
            apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, target));
        }
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) {
        apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, rank));
        return;
    }
}

static void handle_app_key(struct spiral_server *server, uint32_t mods, xkb_keysym_t sym) {
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool super = (mods & WLR_MODIFIER_LOGO) != 0;
    struct spiral_app_state *app = &server->app;

    if (app->input_mode != AINPUT_NONE) {
        server->pending_g = false;
        if (sym == XKB_KEY_Escape) {
            if (app->input_mode == AINPUT_SEARCH) spiral_apps_clear_search(app, &server->cfg, &server->widgets);
            else spiral_apps_cancel_input(app);
            redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            if (app->input_mode == AINPUT_SEARCH) {
                if (app->selected_rank > 0 && app->selected_rank < app->cell_count) {
                    app->input_mode = AINPUT_NONE;
                    apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, app->selected_rank));
                } else {
                    redraw(server);
                }
            } else {
                apply_app_result(server, spiral_apps_commit_input(app, &server->cfg, &server->widgets));
            }
        } else if (app->input_mode == AINPUT_SEARCH && ctrl && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
            app->selected_rank = 0;
            app->active_is_keyboard = false;
            redraw(server);
        } else if (app->input_mode == AINPUT_SEARCH && ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
            int next = spiral_step_rank(app->cell_count, app->selected_rank, +1);
            if (next >= 0) {
                app->selected_rank = next;
                app->active_is_keyboard = (next > 0);
            }
            redraw(server);
        } else if (app->input_mode == AINPUT_SEARCH &&
                   (sym == XKB_KEY_Down || sym == XKB_KEY_Up || sym == XKB_KEY_Left || sym == XKB_KEY_Right)) {
            int dr = (sym == XKB_KEY_Down) - (sym == XKB_KEY_Up);
            int dc = (sym == XKB_KEY_Right) - (sym == XKB_KEY_Left);
            app->input_mode = AINPUT_NONE;
            int next = spiral_move_rank(&app->layout, app->cell_count, app->selected_rank, dr, dc);
            if (next >= 0) {
                app->selected_rank = next;
                app->active_is_keyboard = true;
            }
            redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_apps_input_backspace(app, &server->cfg, &server->widgets);
            redraw(server);
        } else if (!ctrl) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_apps_input_append(app, &server->cfg, &server->widgets, bytes);
                redraw(server);
            }
        }
        return;
    }

    if (ctrl && !alt && !super && app->search_query[0] != '\0' &&
        (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
        app->input_mode = AINPUT_SEARCH;
        app->selected_rank = 0;
        app->active_is_keyboard = false;
        redraw(server);
        return;
    }

    int count = app->cell_count;
    int rank = app->selected_rank;
    int next_rank = rank;
    if (handle_spiral_nav_key(&app->layout, count, rank, &server->pending_g, mods, sym, server->cfg.vim_keys, &next_rank)) {
        if (next_rank != rank) {
            app->selected_rank = next_rank;
            app->pointer_on_cell = false;
            app->active_is_keyboard = true;
            redraw(server);
        }
        return;
    }

    if (sym == XKB_KEY_slash) {
        spiral_apps_begin_search(app);
        redraw(server);
        return;
    }
    if (sym == XKB_KEY_Escape || sym == XKB_KEY_BackSpace) {
        apply_app_result(server, spiral_apps_back(app, &server->cfg, &server->widgets));
        return;
    }
    if (sym == XKB_KEY_Home) {
        app->selected_rank = 0;
        app->pointer_on_cell = false;
        app->active_is_keyboard = false;
        redraw(server);
        return;
    }
    if (sym == XKB_KEY_plus || sym == XKB_KEY_equal || sym == XKB_KEY_bracketright) {
        apply_app_result(server, spiral_apps_secondary_rank(app, &server->cfg, &server->widgets, rank, false));
        return;
    }
    if (sym == XKB_KEY_minus || sym == XKB_KEY_underscore || sym == XKB_KEY_bracketleft ||
        (!ctrl && !alt && !super && (sym == XKB_KEY_d || sym == XKB_KEY_D))) {
        apply_app_result(server, spiral_apps_secondary_rank(app, &server->cfg, &server->widgets, rank, true));
        return;
    }
    if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
        int target = (int)(sym - XKB_KEY_1);
        if (target < count) {
            apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, target));
        }
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
        (!ctrl && !alt && !super && sym == XKB_KEY_space)) {
        apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, rank));
        return;
    }
}

static bool handle_keybinding(struct spiral_server *server, uint32_t mods, xkb_keysym_t sym) {
    bool super = (mods & WLR_MODIFIER_LOGO) != 0;
    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    bool shift = (mods & WLR_MODIFIER_SHIFT) != 0;

    /* Ctrl+Alt+F1..F12 switches TTY, ahead of any editor or app input */
    if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
        if (server->session) {
            wlr_session_change_vt(server->session, sym - XKB_KEY_XF86Switch_VT_1 + 1);
        }
        return true;
    }

    /* While locked every key belongs to the password field. */
    if (server->locked) {
        spiral_lock_key(server, mods, sym);
        return true;
    }

    /* Lock the screen (Super+L or Ctrl+Alt+L) */
    if ((super || (ctrl && alt)) && !shift && (sym == XKB_KEY_l || sym == XKB_KEY_L)) {
        spiral_lock(server);
        return true;
    }

    /* Reload the config file (Super+Shift+R or Alt+Shift+R) */
    if ((super || alt) && !ctrl && shift && (sym == XKB_KEY_R || sym == XKB_KEY_r)) {
        reload_config(server);
        return true;
    }

    /* A focused layer surface takes the keyboard; only Quit and Reload stay ours. */
    if (server->layer_focus &&
        !((super || alt) && shift && (sym == XKB_KEY_Q || sym == XKB_KEY_q))) {
        return false;
    }

    if (server->prompt_active) {
        handle_prompt_key(server, sym);
        return true;
    }

    /* Quit Spiral */
    if ((super || alt) && shift && (sym == XKB_KEY_Q || sym == XKB_KEY_q)) {
        server->quit_requested = true;
        wl_display_terminate(server->wl_display);
        return true;
    }

    /* Open / toggle Settings app (Ctrl+, / Alt+, / Super+,) */
    if ((ctrl || alt || super) && sym == XKB_KEY_comma) {
        if (server->settings_visible) show_home(server);
        else show_settings(server);
        return true;
    }

    /* Toggle Home spiral <-> focused app (closes Settings if open) */
    if (((super || alt) && (sym == XKB_KEY_g || sym == XKB_KEY_G)) ||
        (super && sym == XKB_KEY_space) ||
        sym == XKB_KEY_F9) {
        if (server->settings_visible || server->app_visible) {
            show_home(server);
        } else if (server->home_visible && server->focused && server->focused->mapped) {
            focus_toplevel(server, server->focused);
        } else {
            show_home(server);
        }
        return true;
    }

    if (super && !ctrl && !alt && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
        show_app(server, SPIRAL_APP_NOTIFICATIONS);
        return true;
    }

    if (server->app_visible) {
        handle_app_key(server, mods, sym);
        return true;
    }

    if (server->settings_visible) {
        handle_settings_key(server, mods, sym);
        return true;
    }

    /* Close active app */
    if ((super || alt) && (sym == XKB_KEY_c || sym == XKB_KEY_C) &&
        !server->home_visible && server->focused) {
        tl_close(server->focused);
        return true;
    }

    /* Cycle open apps */
    if (alt && sym == XKB_KEY_Tab) {
        cycle_toplevel(server);
        return true;
    }

    /* Home-local shortcuts */
    if (server->home_visible) {
        if (server->search.active) {
            handle_search_key(server, mods, sym);
            return true;
        }
        int count = visible_count(server);
        int rank = server->selected_rank;
        int next_rank = rank;
        if (handle_spiral_nav_key(&server->layout, count, rank, &server->pending_g,
                                  mods, sym, server->cfg.vim_keys, &next_rank)) {
            if (next_rank != rank) select_rank(server, next_rank, true);
            return true;
        }
        if (sym == XKB_KEY_Escape || sym == XKB_KEY_Home) {
            if (sym == XKB_KEY_Escape) clear_prompt_feedback(server);
            select_rank(server, 0, false);
            return true;
        }
        if (sym == XKB_KEY_plus || sym == XKB_KEY_equal || sym == XKB_KEY_bracketright) {
            change_max_cells(server, +1);
            return true;
        }
        if (sym == XKB_KEY_minus || sym == XKB_KEY_underscore || sym == XKB_KEY_bracketleft) {
            change_max_cells(server, -1);
            return true;
        }
        if (!ctrl && !alt && !super && sym == XKB_KEY_slash) {
            server->pending_g = false;
            spiral_search_open(&server->search, &server->cfg, &server->settings);
            redraw(server);
            return true;
        }
        if (!ctrl && !alt && !super && sym == XKB_KEY_question) {
            set_prompt(server, true);
            return true;
        }
        if (sym == XKB_KEY_comma) {
            show_settings(server);
            return true;
        }
        if (shift && !ctrl && !alt && !super && (sym == XKB_KEY_L || sym == XKB_KEY_l)) {
            if (server->cfg.llm.provider == LLM_PROVIDER_NONE) return true;
            spiral_llm_request_sync(&server->llm, &server->cfg, &server->learner,
                                    &server->widgets, NULL);
            server->last_llm_sync = time(NULL);
            redraw(server);
            return true;
        }
        if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
            rank = (int)(sym - XKB_KEY_1);
            if (rank == 0 && server->prompt_feedback[0]) set_prompt(server, true);
            else if (rank < count) activate_widget_cell(server, server->learner.ordered_indices[rank]);
            return true;
        }
        if (rank < 0 || rank >= count) return false;
        int idx = server->learner.ordered_indices[rank];
        if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
            (!ctrl && !alt && !super && sym == XKB_KEY_space)) {
            if (rank == 0 && server->prompt_feedback[0]) set_prompt(server, true);
            else activate_widget_cell(server, idx);
            return true;
        }
        bool pin = !ctrl && !alt && !super && (sym == XKB_KEY_p || sym == XKB_KEY_P);
        if (pin || (!ctrl && !alt && !super && (sym == XKB_KEY_d || sym == XKB_KEY_D))) {
            adjust_priority(server, idx, pin);
            return true;
        }
    }

    return false;
}

static void handle_keyboard_modifiers(struct wl_listener *listener, void *data) {
    struct spiral_keyboard *kb = wl_container_of(listener, kb, modifiers);
    (void)data;
    wlr_seat_set_keyboard(kb->server->seat, kb->wlr_keyboard);
    wlr_seat_keyboard_notify_modifiers(kb->server->seat, &kb->wlr_keyboard->modifiers);
}

static void handle_keyboard_key(struct wl_listener *listener, void *data) {
    struct spiral_keyboard *kb = wl_container_of(listener, kb, key);
    struct spiral_server *server = kb->server;
    struct wlr_keyboard_key_event *ev = data;

    uint32_t keycode = ev->keycode + 8;
    const xkb_keysym_t *syms;
    int nsyms = xkb_state_key_get_syms(kb->wlr_keyboard->xkb_state, keycode, &syms);
    uint32_t mods = wlr_keyboard_get_modifiers(kb->wlr_keyboard);

    bool handled = false;
    if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        server->launch_session = 0;
        note_user_activity(server);
        for (int i = 0; i < nsyms; i++) {
            if (handle_keybinding(server, mods, syms[i])) {
                handled = true;
                break;
            }
        }
    }

    if (!handled && !server->locked && (server->layer_focus || spiral_app_view(server))) {
        wlr_seat_set_keyboard(server->seat, kb->wlr_keyboard);
        wlr_seat_keyboard_notify_key(server->seat, ev->time_msec, ev->keycode, ev->state);
    }
}

static void handle_keyboard_destroy(struct wl_listener *listener, void *data) {
    struct spiral_keyboard *kb = wl_container_of(listener, kb, destroy);
    (void)data;
    wl_list_remove(&kb->modifiers.link);
    wl_list_remove(&kb->key.link);
    wl_list_remove(&kb->destroy.link);
    wl_list_remove(&kb->link);
    free(kb);
}

static void handle_new_input(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, new_input);
    struct wlr_input_device *dev = data;

    if (dev->type == WLR_INPUT_DEVICE_POINTER) {
        wlr_cursor_attach_input_device(server->cursor, dev);
    } else if (dev->type == WLR_INPUT_DEVICE_KEYBOARD) {
        struct wlr_keyboard *wlr_kb = wlr_keyboard_from_input_device(dev);
        struct spiral_keyboard *kb = calloc(1, sizeof(*kb));
        kb->server = server;
        kb->wlr_keyboard = wlr_kb;

        if (!configure_keyboard(server, wlr_kb)) toast_bad_keymap(server);

        kb->modifiers.notify = handle_keyboard_modifiers;
        wl_signal_add(&wlr_kb->events.modifiers, &kb->modifiers);
        kb->key.notify = handle_keyboard_key;
        wl_signal_add(&wlr_kb->events.key, &kb->key);
        kb->destroy.notify = handle_keyboard_destroy;
        wl_signal_add(&dev->events.destroy, &kb->destroy);

        wlr_seat_set_keyboard(server->seat, wlr_kb);
        wl_list_insert(&server->keyboards, &kb->link);
    }

    uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
    if (!wl_list_empty(&server->keyboards)) caps |= WL_SEAT_CAPABILITY_KEYBOARD;
    wlr_seat_set_capabilities(server->seat, caps);
}

static void handle_request_cursor(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, request_cursor);
    struct wlr_seat_pointer_request_set_cursor_event *ev = data;
    if (server->locked) return;
    if (server->seat->pointer_state.focused_client == ev->seat_client) {
        wlr_cursor_set_surface(server->cursor, ev->surface, ev->hotspot_x, ev->hotspot_y);
    }
}

static void handle_request_set_selection(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, request_set_selection);
    struct wlr_seat_request_set_selection_event *ev = data;
    wlr_seat_set_selection(server->seat, ev->source, ev->serial);
}

static void handle_request_set_primary_selection(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, request_set_primary_selection);
    struct wlr_seat_request_set_primary_selection_event *ev = data;
    wlr_seat_set_primary_selection(server->seat, ev->source, ev->serial);
}

static void handle_request_start_drag(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, request_start_drag);
    struct wlr_seat_request_start_drag_event *ev = data;
    if (!server->locked &&
        wlr_seat_validate_pointer_grab_serial(server->seat, ev->origin, ev->serial)) {
        wlr_seat_start_pointer_drag(server->seat, ev->drag, ev->serial);
        return;
    }
    if (ev->drag->source) wlr_data_source_destroy(ev->drag->source);
}

static void handle_drag_destroy(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, drag_destroy);
    (void)data;
    wl_list_remove(&server->drag_destroy.link);
    /* Focus changes are held back during a drag, so apply the current one now. */
    spiral_restore_keyboard_focus(server);
}

static void handle_start_drag(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, start_drag);
    struct wlr_drag *drag = data;
    server->drag_destroy.notify = handle_drag_destroy;
    wl_signal_add(&drag->events.destroy, &server->drag_destroy);
    wlr_scene_node_set_position(&server->drag_tree->node, server->cursor->x, server->cursor->y);
    /* The scene removes the icon together with its surface. */
    if (drag->icon) wlr_scene_drag_icon_create(server->drag_tree, drag->icon);
}

static bool grant_focus(struct spiral_server *server, struct spiral_toplevel *tl) {
    if (!server->launch_session || monotonic_seconds() >= server->launch_deadline ||
        server->locked ||
        server->settings_visible || server->prompt_active || server->search.active ||
        (server->app_visible && server->app.input_mode != AINPUT_NONE)) return false;
    server->launch_session = 0;
    if (server->last_launched_widget >= 0) tl->widget_idx = server->last_launched_widget;
    focus_toplevel(server, tl);
    return true;
}

/* Grant only if pid belongs to the session Spiral just launched. */
bool spiral_grant_focus(struct spiral_server *server, struct spiral_toplevel *tl, pid_t pid) {
    return server->launch_session && pid > 0 && getsid(pid) == server->launch_session &&
           grant_focus(server, tl);
}

static void handle_request_activate(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, request_activate);
    struct wlr_xdg_activation_v1_request_activate_event *ev = data;
    if (!server->launch_session ||
        strcmp(server->launch_token, wlr_xdg_activation_token_v1_get_name(ev->token))) return;
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        if (tl->mapped && tl_surface(tl) == ev->surface) {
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
    pid_t pid = 0;
    wl_client_get_credentials(wl_resource_get_client(tl->xdg_toplevel->resource), &pid, NULL, NULL);
    if (spiral_grant_focus(server, tl, pid)) return;
    update_scene_visibility(server);
}

void spiral_toplevel_unmapped(struct spiral_server *server, struct spiral_toplevel *tl) {
    if (server->focused == tl) {
        record_focus_dwell(server, tl);
        server->focused = NULL;
        if (spiral_app_view(server)) show_home(server);
    } else {
        redraw(server);
    }
}

static void handle_toplevel_unmap(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, unmap);
    (void)data;
    tl->mapped = false;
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
        fit_toplevel_to_output(tl->server, tl);
        wlr_xdg_surface_schedule_configure(tl->xdg_toplevel->base);
    }
}

static void handle_toplevel_request_fullscreen(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, request_fullscreen);
    (void)data;
    fit_toplevel_to_output(tl->server, tl);
}

static void handle_toplevel_meta(struct wl_listener *listener, void *data) {
    (void)listener;
    (void)data;
}

static void handle_toplevel_destroy(struct wl_listener *listener, void *data) {
    struct spiral_toplevel *tl = wl_container_of(listener, tl, destroy);
    struct spiral_server *server = tl->server;
    (void)data;

    if (server->focused == tl) {
        record_focus_dwell(server, tl);
        server->focused = NULL;
    }
    wl_list_remove(&tl->map.link);
    wl_list_remove(&tl->unmap.link);
    wl_list_remove(&tl->commit.link);
    wl_list_remove(&tl->destroy.link);
    wl_list_remove(&tl->request_fullscreen.link);
    wl_list_remove(&tl->set_title.link);
    wl_list_remove(&tl->set_app_id.link);
    wl_list_remove(&tl->link);
    free(tl);

    if (!server->focused && !server->home_visible && !server->settings_visible && !server->app_visible) {
        show_home(server);
    } else {
        redraw(server);
    }
}

static void handle_new_xdg_toplevel(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, new_xdg_toplevel);
    struct wlr_xdg_toplevel *xdg_tl = data;

    struct spiral_toplevel *tl = calloc(1, sizeof(*tl));
    tl->server = server;
    tl->xdg_toplevel = xdg_tl;
    tl->widget_idx = -1;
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
    tl->set_title.notify = handle_toplevel_meta;
    wl_signal_add(&xdg_tl->events.set_title, &tl->set_title);
    tl->set_app_id.notify = handle_toplevel_meta;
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
        struct spiral_output *out = primary_output(server);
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

static void handle_output_frame(struct wl_listener *listener, void *data) {
    struct spiral_output *out = wl_container_of(listener, out, frame);
    struct spiral_server *server = out->server;
    (void)data;

    render_buffers_if_dirty(server);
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
    server->home_dirty = true;
    server->settings_dirty = server->settings_visible;
    server->app_dirty = server->app_visible;
    redraw(server);
}

static void handle_layout_change(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, layout_change);
    outputs_changed(server);
}

static void apply_output_scales(struct spiral_server *server) {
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

    apply_output_scales(server); /* mode is now current, so density is known */
    outputs_changed(server);
}

static int handle_children(void *data) {
    struct spiral_server *server = data;
    pid_t pid;
    int status;
    bool changed = false;
    while ((pid = spiral_llm_reap_child(&server->llm, &status)) > 0)
        changed |= spiral_media_complete(pid, status);
    if (changed) redraw(server);
    spiral_bus_dispatch(server);
    wl_event_source_timer_update(server->child_timer, spiral_media_poll() ? 30 : 250);
    return 0;
}

/* A visible client asked us not to idle (video playback, presentations). */
static bool idle_inhibited(struct spiral_server *server) {
    struct wlr_idle_inhibitor_v1 *in;
    wl_list_for_each(in, &server->idle_inhibit->inhibitors, link) {
        struct wlr_surface *root = wlr_surface_get_root_surface(in->surface);
        if (!root->mapped) continue;
        if (spiral_app_view(server) && server->focused && root == tl_surface(server->focused))
            return true;
        if (wlr_layer_surface_v1_try_from_wlr_surface(root)) return true;
    }
    return false;
}

static int handle_refresh_timer(void *data) {
    struct spiral_server *server = data;

    struct spiral_llm_response res;
    if (spiral_llm_poll_result(&server->llm, &res)) {
        server->widgets.llm_online = res.online;
        safe_copy(server->widgets.ai_status, sizeof(server->widgets.ai_status), res.status);
        safe_copy(server->widgets.ai_insight, sizeof(server->widgets.ai_insight), res.insight);
        if (res.prompt_id && res.prompt_id == server->prompt_response_id) {
            const char *feedback = res.ok && res.insight[0] ? res.insight : res.status;
            safe_copy(server->prompt_feedback, sizeof(server->prompt_feedback), feedback);
            server->prompt_response_id = 0;
        }
        if (res.ok) {
            const char *ids[SPIRAL_MAX_WIDGETS];
            const char *hints[SPIRAL_MAX_WIDGETS];
            for (size_t i = 0; i < res.count; i++) {
                ids[i] = res.ids[i];
                hints[i] = res.hints[i];
            }
            spiral_learner_apply_llm(&server->learner, &server->cfg,
                                     ids, res.scores, hints, res.count, res.insight);
        }
        server->home_dirty = true;
    }

    time_t now = time(NULL);
    if (idle_inhibited(server)) {
        server->last_input_ts = server->is_idle ? server->last_input_ts : now;
    } else if (server->session && !server->locked && server->cfg.lock_after_min > 0 &&
               difftime(now, server->last_input_ts) >= server->cfg.lock_after_min * 60.0) {
        spiral_lock(server);
    }
    if (server->locked) redraw(server); /* keep the lock screen clock current */
    if (!server->is_idle && server->last_input_ts > 0 &&
        difftime(now, server->last_input_ts) >= SPIRAL_IDLE_THRESHOLD_SEC) {
        int idle_sec = (int)difftime(now, server->last_input_ts);
        server->is_idle = true;
        server->idle_since = server->last_input_ts;
        if (server->focused && !server->home_visible && !server->settings_visible && !server->app_visible) {
            record_focus_dwell(server, server->focused);
        }
        spiral_learner_record_idle(&server->learner, true, idle_sec, now);
    }
    if (server->cfg.llm.provider != LLM_PROVIDER_NONE &&
        server->cfg.llm.sync_interval_sec > 0 &&
        !spiral_llm_is_busy(&server->llm) &&
        difftime(now, server->last_llm_sync) >= server->cfg.llm.sync_interval_sec) {
        spiral_llm_request_sync(&server->llm, &server->cfg, &server->learner, &server->widgets, NULL);
        server->last_llm_sync = now;
    }

    if (spiral_weather_tick(&server->weather, &server->cfg)) {
        refresh_widgets(server);
        server->home_dirty = true;
        if (server->app_visible && server->app.kind == SPIRAL_APP_WEATHER &&
            server->app.input_mode == AINPUT_NONE)
            spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        redraw(server);
    }

    if (server->home_visible) {
        /* Keep the current target steady during navigation and editing. */
        if (server->active_is_keyboard || server->pointer_on_cell ||
            server->selected_rank != 0 || server->prompt_active) {
            refresh_widgets(server);
        } else {
            refresh_and_rank(server);
        }
    } else if (server->app_visible && server->app.input_mode == AINPUT_NONE &&
               (server->app.kind == SPIRAL_APP_CLOCK || server->app.kind == SPIRAL_APP_SYSTEM ||
                server->app.kind == SPIRAL_APP_NETWORK || server->app.kind == SPIRAL_APP_MEDIA)) {
        refresh_widgets(server);
        spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        redraw(server);
    }

    wl_event_source_timer_update(server->refresh_timer, 2000);
    return 0;
}

static int handle_save_timer(void *data) {
    struct spiral_server *server = data;
    maybe_auto_add_apps(server, false);
    if (server->learner.dirty) {
        spiral_learner_save(&server->learner, server->cfg.state_path);
    }
    wl_event_source_timer_update(server->save_timer, 15000);
    return 0;
}

int spiral_server_init(struct spiral_server *server,
                       const char *config_path,
                       int max_cells_override,
                       const char *startup_cmd,
                       bool open_settings,
                       const char *initial_app) {
    memset(server, 0, sizeof(*server));
    enum spiral_app_kind start_app = spiral_app_kind_from_name(initial_app);
    bool start_settings = open_settings || (initial_app && strcasecmp(initial_app, "settings") == 0);
    server->home_visible = !start_settings && start_app == SPIRAL_APP_NONE;
    server->home_dirty = true;
    server->settings_visible = start_settings;
    server->settings_dirty = start_settings;
    server->app_visible = (!start_settings && start_app != SPIRAL_APP_NONE);
    server->app_dirty = server->app_visible;
    server->selected_rank = 0;
    server->active_is_keyboard = false;
    server->last_launched_widget = -1;
    server->last_input_ts = time(NULL);
    server->startup_cmd = startup_cmd;
    server->max_cells_override = max_cells_override;

    spiral_config_init_defaults(&server->cfg);
    spiral_config_load(&server->cfg, config_path);
    if (max_cells_override > 0) {
        server->cfg.max_cells = spiral_normalize_max_cells(max_cells_override);
    }

    spiral_widgets_init(&server->widgets);
    server->widgets.notifications = &server->notify;
    server->auth_fd = -1;
    wl_list_init(&server->layers);
    spiral_learner_init(&server->learner, &server->cfg);
    spiral_learner_load(&server->learner, server->cfg.state_path);
    maybe_auto_add_apps(server, true);
    refresh_and_rank(server);

    spiral_settings_init(&server->settings, &server->cfg);
    spiral_search_init(&server->search);
    spiral_search_set_learner(&server->search, &server->learner);
    server->settings.selected_rank = 0;
    if (server->app_visible) {
        spiral_apps_open(&server->app, start_app, &server->cfg, &server->widgets);
    }

    spiral_llm_init(&server->llm, &server->cfg.llm);

    wlr_log_init(WLR_INFO, NULL);

    server->wl_display = wl_display_create();
    if (!server->wl_display) return -1;
    server->event_loop = wl_display_get_event_loop(server->wl_display);

    server->backend = wlr_backend_autocreate(server->event_loop, &server->session);
    if (!server->backend) return -1;

    server->renderer = wlr_renderer_autocreate(server->backend);
    if (!server->renderer) return -1;
    wlr_renderer_init_wl_display(server->renderer, server->wl_display);

    server->allocator = wlr_allocator_autocreate(server->backend, server->renderer);
    if (!server->allocator) return -1;

    struct wlr_compositor *compositor =
        wlr_compositor_create(server->wl_display, 6, server->renderer);
    if (!compositor) return -1;
    wlr_subcompositor_create(server->wl_display);
    wlr_data_device_manager_create(server->wl_display);
    wlr_primary_selection_v1_device_manager_create(server->wl_display);
    /* Clipboard managers use the clipboard without focus; older ones need the wlr version. */
    wlr_ext_data_control_manager_v1_create(server->wl_display, 1);
    wlr_data_control_manager_v1_create(server->wl_display);

    server->output_layout = wlr_output_layout_create(server->wl_display);
    wl_list_init(&server->outputs);
    server->new_output.notify = handle_new_output;
    wl_signal_add(&server->backend->events.new_output, &server->new_output);

    server->layout_change.notify = handle_layout_change;
    wl_signal_add(&server->output_layout->events.change, &server->layout_change);
    wlr_xdg_output_manager_v1_create(server->wl_display, server->output_layout);
    wlr_viewporter_create(server->wl_display);
    wlr_fractional_scale_manager_v1_create(server->wl_display, 1);

    /* Creation order is stacking order, bottom to top. */
    server->scene = wlr_scene_create();
    server->scene_layout = wlr_scene_attach_output_layout(server->scene, server->output_layout);
    server->layer_tree[0] = wlr_scene_tree_create(&server->scene->tree);
    server->layer_tree[1] = wlr_scene_tree_create(&server->scene->tree);
    server->app_tree = wlr_scene_tree_create(&server->scene->tree);
    server->x_popup_tree = wlr_scene_tree_create(&server->scene->tree);
    server->overlay_tree = wlr_scene_tree_create(&server->scene->tree);
    server->layer_tree[2] = wlr_scene_tree_create(&server->scene->tree);
    server->layer_tree[3] = wlr_scene_tree_create(&server->scene->tree);
    server->toast_tree = wlr_scene_tree_create(&server->scene->tree);
    server->drag_tree = wlr_scene_tree_create(&server->scene->tree);
    server->lock_tree = wlr_scene_tree_create(&server->scene->tree);
    static const float black[4] = {0, 0, 0, 1};
    server->lock_rect = wlr_scene_rect_create(server->lock_tree, 0, 0, black);
    if (!server->lock_rect) return -1;
    wlr_scene_node_set_enabled(&server->lock_tree->node, false);
    server->idle_inhibit = wlr_idle_inhibit_v1_create(server->wl_display);
    if (!server->idle_inhibit) return -1;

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

    server->cursor = wlr_cursor_create();
    wlr_cursor_attach_output_layout(server->cursor, server->output_layout);
    server->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
    wlr_xcursor_manager_load(server->cursor_mgr, 1.0f);

    server->cursor_motion.notify = handle_cursor_motion;
    wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);
    server->cursor_motion_absolute.notify = handle_cursor_motion_absolute;
    wl_signal_add(&server->cursor->events.motion_absolute, &server->cursor_motion_absolute);
    server->cursor_button.notify = handle_cursor_button;
    wl_signal_add(&server->cursor->events.button, &server->cursor_button);
    server->cursor_axis.notify = handle_cursor_axis;
    wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);
    server->cursor_frame.notify = handle_cursor_frame;
    wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);

    wl_list_init(&server->keyboards);
    server->seat = wlr_seat_create(server->wl_display, "seat0");
    server->new_input.notify = handle_new_input;
    wl_signal_add(&server->backend->events.new_input, &server->new_input);
    server->request_cursor.notify = handle_request_cursor;
    wl_signal_add(&server->seat->events.request_set_cursor, &server->request_cursor);
    server->request_set_selection.notify = handle_request_set_selection;
    wl_signal_add(&server->seat->events.request_set_selection, &server->request_set_selection);
    server->request_set_primary_selection.notify = handle_request_set_primary_selection;
    wl_signal_add(&server->seat->events.request_set_primary_selection,
                  &server->request_set_primary_selection);
    server->request_start_drag.notify = handle_request_start_drag;
    wl_signal_add(&server->seat->events.request_start_drag, &server->request_start_drag);
    server->start_drag.notify = handle_start_drag;
    wl_signal_add(&server->seat->events.start_drag, &server->start_drag);

    const char *socket = wl_display_add_socket_auto(server->wl_display);
    if (!socket) return -1;
    safe_copy(server->socket_name, sizeof(server->socket_name), socket);
    setenv("WAYLAND_DISPLAY", socket, 1);
    spiral_xwayland_init(server, compositor);

    server->child_timer = wl_event_loop_add_timer(server->event_loop, handle_children, server);
    if (!server->child_timer) return -1;
    wl_event_source_timer_update(server->child_timer, 30);

    server->refresh_timer = wl_event_loop_add_timer(server->event_loop, handle_refresh_timer, server);
    wl_event_source_timer_update(server->refresh_timer, 2000);

    server->save_timer = wl_event_loop_add_timer(server->event_loop, handle_save_timer, server);
    wl_event_source_timer_update(server->save_timer, 15000);

    spiral_bus_init(server);
    return 0;
}

int spiral_server_run(struct spiral_server *server) {
    if (!wlr_backend_start(server->backend)) {
        fprintf(stderr, "spiral: failed to start wlroots backend\n");
        return 1;
    }

    wlr_log(WLR_INFO, "Spiral (%d max cells) compositor running on WAYLAND_DISPLAY=%s",
            server->cfg.max_cells, server->socket_name);

    if (server->cfg.llm.provider != LLM_PROVIDER_NONE && server->cfg.llm.sync_interval_sec > 0) {
        spiral_llm_request_sync(&server->llm, &server->cfg, &server->learner, &server->widgets, NULL);
        server->last_llm_sync = time(NULL);
    }

    if (server->startup_cmd && server->startup_cmd[0]) {
        spawn_command(server, server->startup_cmd, LAUNCH_SHELL, -1);
    }

    wl_display_run(server->wl_display);
    return 0;
}

void spiral_server_destroy(struct spiral_server *server) {
    if (server->focused) {
        record_focus_dwell(server, server->focused);
    }
    spiral_learner_save(&server->learner, server->cfg.state_path);
    spiral_llm_destroy(&server->llm);
    spiral_weather_finish(&server->weather);
    spiral_ui_clear_wallpaper_cache();

    spiral_bus_finish(server);
    spiral_toast_finish(server);
    spiral_lock_finish(server);
    spiral_xwayland_finish(server);
    if (server->child_timer) wl_event_source_remove(server->child_timer);
    if (server->refresh_timer) wl_event_source_remove(server->refresh_timer);
    if (server->save_timer) wl_event_source_remove(server->save_timer);
    if (server->wl_display) wl_display_destroy_clients(server->wl_display);
    if (server->cursor) {
        wl_list_remove(&server->cursor_motion.link);
        wl_list_remove(&server->cursor_motion_absolute.link);
        wl_list_remove(&server->cursor_button.link);
        wl_list_remove(&server->cursor_axis.link);
        wl_list_remove(&server->cursor_frame.link);
        wlr_cursor_destroy(server->cursor);
    }
    if (server->cursor_mgr) wlr_xcursor_manager_destroy(server->cursor_mgr);
    if (server->activation) wl_list_remove(&server->request_activate.link);
    if (server->xdg_shell) {
        wl_list_remove(&server->new_xdg_toplevel.link);
        wl_list_remove(&server->new_xdg_popup.link);
    }
    if (server->deco_mgr) wl_list_remove(&server->new_decoration.link);
    if (server->seat) {
        wl_list_remove(&server->request_cursor.link);
        wl_list_remove(&server->request_set_selection.link);
        wl_list_remove(&server->request_set_primary_selection.link);
        wl_list_remove(&server->request_start_drag.link);
        wl_list_remove(&server->start_drag.link);
        wl_list_remove(&server->new_input.link);
    }
    spiral_layer_finish(server);
    if (server->output_layout) {
        wl_list_remove(&server->new_output.link);
        wl_list_remove(&server->layout_change.link);
    }
    if (server->scene) wlr_scene_node_destroy(&server->scene->tree.node);
    if (server->wl_display) wl_display_destroy(server->wl_display);
}
