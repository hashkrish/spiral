#define _GNU_SOURCE
#include <spawn.h>
#include <sys/wait.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include "spiral_db.h"
#include "spiral_internal.h"
#include "spiral_session.h"
#include "spiral_capture.h"
#include "spiral_gpu.h"
#include "spiral_input.h"
#include "spiral_render.h"
#include "spiral_ui.h"
#include "spiral_media.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wlr/util/log.h>

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

bool spiral_client_view(const struct spiral_server *server) {
    return !server->home_visible && !server->settings_visible && !server->app_visible;
}

bool spiral_app_view(const struct spiral_server *server) {
    return spiral_client_view(server) && !server->switcher.visible;
}

void spiral_redraw(struct spiral_server *server) {
    if (server->home_visible) server->home_dirty = true;
    if (server->settings_visible) server->settings_dirty = true;
    if (server->app_visible) server->app_dirty = true;
    if (server->switcher.visible) server->switcher.dirty = true;
    if (server->locked) server->lock_dirty = true;
    else if (spiral_app_view(server)) return;
    if (!server->output_layout) return;
    struct spiral_output *out = spiral_primary_output(server);
    if (out) wlr_output_schedule_frame(out->wlr_output);
}

void spiral_refresh_widgets(struct spiral_server *server) {
    const char *hints[SPIRAL_MAX_WIDGETS] = {0};
    for (size_t i = 0; i < server->cfg.widget_count; i++) {
        hints[i] = server->learner.stats[i].llm_hint;
    }
    spiral_widgets_refresh(&server->widgets, &server->cfg, hints, server->learner.total_interactions);
    spiral_redraw(server);
}

void spiral_refresh_and_rank(struct spiral_server *server) {
    spiral_refresh_widgets(server);
    spiral_learner_rank(&server->learner, &server->cfg, &server->widgets, time(NULL));
}

int spiral_visible_count(const struct spiral_server *server) {
    int cap = spiral_normalize_max_cells(server->cfg.max_cells);
    return server->learner.ranked_count < cap ? server->learner.ranked_count : cap;
}

void spiral_select_rank(struct spiral_server *server, int rank, bool keyboard) {
    server->selected_rank = rank;
    server->pointer_on_cell = false;
    server->active_is_keyboard = keyboard;
    spiral_redraw(server);
}

void spiral_clear_prompt_feedback(struct spiral_server *server) {
    server->actions_prompt_id = 0;
    spiral_sub_close(server);
    server->prompt_response_id = 0;
    server->prompt_feedback[0] = '\0';
}

void spiral_set_prompt(struct spiral_server *server, bool active) {
    if (active && !spiral_visible_count(server)) return;
    if (active) spiral_clear_prompt_feedback(server);
    server->prompt_active = active;
    server->pending_g = false;
    server->pointer_on_cell = false;
    server->prompt_buf[0] = '\0';
    server->prompt_len = 0;
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    spiral_redraw(server);
}

void spiral_update_visibility(struct spiral_server *server) {
    if (!server->home_visible) {
        server->actions_prompt_id = 0;
        spiral_sub_close(server);
    }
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
        bool show = spiral_app_view(server) && tl == server->focused && tl->mapped;
        if (tl->scene_tree) wlr_scene_node_set_enabled(&tl->scene_tree->node, show);
    }
    wlr_scene_node_set_enabled(&server->x_popup_tree->node, spiral_app_view(server));
    spiral_pointer_update(server);
}

void spiral_maybe_auto_add_apps(struct spiral_server *server, bool force) {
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

void spiral_show_home(struct spiral_server *server) {
    if (server->focused) {
        spiral_record_focus_dwell(server, server->focused);
        spiral_tl_set_activated(server->focused, false);
    }
    server->settings_visible = false;
    server->app_visible = false;
    server->app_return_to_settings = false;
    server->home_visible = true;
    server->pending_g = false;
    spiral_search_close(&server->search);
    server->actions_prompt_id = 0;
    spiral_sub_close(server);
    spiral_select_rank(server, 0, false);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    spiral_restore_keyboard_focus(server);
    wlr_seat_pointer_clear_focus(server->seat);
    spiral_maybe_auto_add_apps(server, false);
    spiral_refresh_and_rank(server);
    spiral_update_visibility(server);
}

void spiral_show_settings(struct spiral_server *server) {
    if (server->focused) {
        spiral_record_focus_dwell(server, server->focused);
        spiral_tl_set_activated(server->focused, false);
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
    spiral_update_visibility(server);
    spiral_redraw(server);
}

void spiral_show_app(struct spiral_server *server, enum spiral_app_kind kind) {
    if (kind == SPIRAL_APP_NONE) return;
    if (server->focused) {
        spiral_record_focus_dwell(server, server->focused);
        spiral_tl_set_activated(server->focused, false);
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
    spiral_update_visibility(server);
    spiral_redraw(server);
}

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
    spiral_update_visibility(server);
    spiral_redraw(server);
}

enum launch_kind { LAUNCH_ARGV, LAUNCH_OPEN, LAUNCH_SHELL };

time_t spiral_monotonic_seconds(void) {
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
            server->launch_deadline = spiral_monotonic_seconds() + 10;
        } else {
            wlr_log(WLR_ERROR, "Application launch failed");
        }
        posix_spawnattr_destroy(&attr);
    }
    free(env);
}

void spiral_apply_app_result(struct spiral_server *server, struct spiral_app_result res) {
    if (res.flags & APP_RES_CONFIG_CHANGED) {
        spiral_refresh_and_rank(server);
        server->home_dirty = true;
    } else if (res.flags & APP_RES_REFRESH_SYS) {
        spiral_refresh_widgets(server);
    }
    if (res.flags & APP_RES_LOCK) spiral_lock(server);
    const char *power = res.flags & APP_RES_SUSPEND ? "Suspend" :
                        res.flags & APP_RES_REBOOT ? "Reboot" :
                        res.flags & APP_RES_POWEROFF ? "PowerOff" : NULL;
    if (power && !spiral_bus_power(server, power))
        spiral_toast_message(server, "Power action unavailable", "No logind connection.", true);
    if (res.flags & APP_RES_NOTIFY) {
        spiral_refresh_widgets(server);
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
        if (back_to_settings) spiral_show_settings(server);
        else spiral_show_home(server);
        return;
    }
    spiral_redraw(server);
}

void spiral_launch_app(struct spiral_server *server, const char *exec) {
    server->auto_add_dirty = true;
    spawn_command(server, exec, LAUNCH_ARGV, -1);
}

/* Widget indices shift when the file adds, removes or reorders widgets. */
static int remap_widget(const struct spiral_config *from, const struct spiral_config *to, int idx) {
    if (idx < 0 || (size_t)idx >= from->widget_count) return -1;
    for (size_t i = 0; i < to->widget_count; i++) {
        if (!strcmp(from->widgets[idx].id, to->widgets[i].id)) return (int)i;
    }
    return -1;
}

/* Re-read the config file and apply it to the running session. */
void spiral_reload_config(struct spiral_server *server) {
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
    server->notify.dirty = true; /* save_notifications may have changed */
    spiral_notifications_persist(server);

    bool keymap_ok = true;
    struct spiral_keyboard *kb;
    wl_list_for_each(kb, &server->keyboards, link) {
        if (!spiral_configure_keyboard(server, kb->wlr_keyboard)) keymap_ok = false;
    }
    spiral_pointer_apply_config(server);

    /* Edits, searches and selections may point at things that are gone. */
    spiral_clear_prompt_feedback(server);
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
    spiral_apply_output_scales(server);
    server->auto_add_dirty = true;
    spiral_refresh_and_rank(server);
    if (server->app_visible) {
        spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        server->app.selected_rank = 0;
    }
    server->home_dirty = true;
    server->settings_dirty = server->settings_visible;
    server->app_dirty = server->app_visible;
    spiral_redraw(server);
    wlr_log(WLR_INFO, "Reloaded %s", server->cfg.config_path);
    if (keymap_ok) spiral_toast_message(server, "Config reloaded", "", false);
    else spiral_toast_bad_keymap(server);
}

void spiral_apply_settings_changes(struct spiral_server *server, unsigned chg) {
    if (chg & SETTINGS_CHG_LLM) {
        spiral_clear_prompt_feedback(server);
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
        server->notify.dirty = true; /* save_notifications may have changed */
        spiral_notifications_persist(server);
        spiral_apply_output_scales(server);
        spiral_pointer_apply_config(server);
        server->auto_add_dirty = true;
        if (server->selected_rank >= server->cfg.max_cells) {
            server->selected_rank = 0;
        }
        spiral_refresh_and_rank(server);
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
        spiral_show_home(server);
        return;
    }
    spiral_redraw(server);
}

void spiral_activate_widget_cell(struct spiral_server *server, int widget_idx) {
    if (widget_idx < 0 || (size_t)widget_idx >= server->cfg.widget_count) return;
    time_t now = time(NULL);
    spiral_learner_record_click(&server->learner, (size_t)widget_idx, now);

    const struct spiral_widget_def *w = &server->cfg.widgets[widget_idx];
    if (w->kind == WIDGET_AI) {
        spiral_set_prompt(server, true);
        return;
    }
    if (w->kind == WIDGET_SETTINGS) {
        spiral_show_settings(server);
        return;
    }
    enum spiral_app_kind app_kind = spiral_app_kind_for_widget(w->kind);
    if (app_kind != SPIRAL_APP_NONE) {
        spiral_show_app(server, app_kind);
        return;
    }

    /* Focus already-running window for this widget if present */
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        if (tl->mapped && spiral_match_widget_toplevel(&server->cfg, widget_idx, tl)) {
            spiral_focus_toplevel(server, tl);
            spiral_refresh_and_rank(server);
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

void spiral_render_buffers_if_dirty(struct spiral_server *server) {
    struct spiral_output *out = spiral_primary_output(server);
    if (!out || out->width <= 0 || out->height <= 0) return;
    spiral_render_set_scale(out->wlr_output->scale);
    spiral_lock_render(server);

    if (server->home_dirty && server->home_visible) {
        struct wlr_buffer *buf = NULL;
        if (server->home_view != HOME_TILES) {
            buf = spiral_sub_render(server, out->width, out->height);
        } else if (server->search.active) {
            spiral_search_compute_layout(&server->search, &server->cfg, out->width, out->height);
            server->layout = server->search.layout;
            struct spiral_screen_spec screen;
            spiral_search_build_screen(&server->search, &screen);
            buf = spiral_render_screen_buffer(out->width, out->height,
                                              &server->cfg, &server->search.layout, &screen);
        } else {
            spiral_layout_ui(&server->layout, spiral_visible_count(server), out->width, out->height,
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
                    if (spiral_match_widget_toplevel(&server->cfg, (int)i, tl)) {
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

    spiral_switcher_render(server); /* last, so it stacks above the view it covers */
}

void spiral_adjust_priority(struct spiral_server *server, int idx, bool pin) {
    if (pin) spiral_learner_toggle_pin(&server->learner, idx, time(NULL));
    else spiral_learner_demote(&server->learner, idx, time(NULL));
    spiral_refresh_and_rank(server);
    /* Follow the widget while it remains visible. */
    int next = 0;
    for (int i = 0; i < spiral_visible_count(server); i++) {
        if (server->learner.ordered_indices[i] == idx) next = i;
    }
    spiral_select_rank(server, next, server->active_is_keyboard);
}

void spiral_apply_prompt(struct spiral_server *server) {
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
    spiral_set_prompt(server, false);
    spiral_select_rank(server, 0, false);
    spiral_refresh_and_rank(server);
    server->actions_prompt_id = server->prompt_response_id;
}

void spiral_activate_search_rank(struct spiral_server *server, int rank) {
    struct spiral_universal_search *us = &server->search;
    if (!us->active || rank < 0 || rank >= us->cell_count) return;
    if (rank == 0) {
        us->typing = true;
        spiral_redraw(server);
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
        spiral_activate_widget_cell(server, item.value);
        break;
    case USEARCH_APP:
        if (item.target[0]) {
            server->auto_add_dirty = true;
            spawn_command(server, item.target, LAUNCH_ARGV, -1);
        }
        break;
    case USEARCH_SETTING:
        spiral_show_settings(server);
        spiral_settings_set_search(&server->settings, &server->cfg, item.target);
        server->settings.search_active = false;
        if (server->settings.cell_count > 1) {
            server->settings.selected_rank = 1;
            server->settings.active_is_keyboard = true;
        }
        spiral_redraw(server);
        break;
    case USEARCH_NOTE:
        spiral_show_app(server, SPIRAL_APP_NOTES);
        if (item.target[0]) {
            spiral_apps_begin_search(&server->app);
            spiral_apps_input_append(&server->app, &server->cfg, &server->widgets, item.target);
            server->app.input_mode = AINPUT_NONE;
            if (server->app.cell_count > 1) {
                server->app.selected_rank = 1;
                server->app.active_is_keyboard = true;
            }
        }
        spiral_redraw(server);
        break;
    case USEARCH_BOOKMARK:
        if (item.target[0]) {
            spawn_command(server, item.target, LAUNCH_OPEN, -1);
        }
        break;
    case USEARCH_FILE:
        if (item.is_dir) {
            spiral_show_app(server, SPIRAL_APP_FILES);
            if (item.target[0]) {
                snprintf(server->app.files_cwd, sizeof(server->app.files_cwd), "%s", item.target);
                spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
            }
            spiral_redraw(server);
        } else if (item.target[0]) {
            spawn_command(server, item.target, LAUNCH_OPEN, -1);
        }
        break;
    default:
        break;
    }
}

static int handle_children(void *data) {
    struct spiral_server *server = data;
    pid_t pid;
    int status;
    bool changed = false;
    while ((pid = spiral_llm_reap_child(&server->llm, &status)) > 0)
        changed |= spiral_media_complete(pid, status);
    if (changed) spiral_redraw(server);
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
        if (spiral_app_view(server) && server->focused && root == spiral_tl_surface(server->focused))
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
            spiral_actions_offer(server, &res);
        }
        server->home_dirty = true;
    }

    time_t now = time(NULL);
    /* Inhibitors are ignored while locked: nothing they cover is visible. */
    if (!server->locked && idle_inhibited(server)) {
        server->last_input_ts = server->is_idle ? server->last_input_ts : now;
    } else {
        if (server->session && !server->locked && server->cfg.lock_after_min > 0 &&
            difftime(now, server->last_input_ts) >= server->cfg.lock_after_min * 60.0)
            spiral_lock(server);
        spiral_power_tick(server, now);
    }
    if (server->locked) spiral_redraw(server); /* keep the lock screen clock current */
    if (!server->is_idle && server->last_input_ts > 0 &&
        difftime(now, server->last_input_ts) >= SPIRAL_IDLE_THRESHOLD_SEC) {
        int idle_sec = (int)difftime(now, server->last_input_ts);
        server->is_idle = true;
        server->idle_since = server->last_input_ts;
        if (server->focused && !server->home_visible && !server->settings_visible && !server->app_visible) {
            spiral_record_focus_dwell(server, server->focused);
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
        spiral_refresh_widgets(server);
        server->home_dirty = true;
        if (server->app_visible && server->app.kind == SPIRAL_APP_WEATHER &&
            server->app.input_mode == AINPUT_NONE)
            spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        spiral_redraw(server);
    }

    if (server->home_visible) {
        /* Keep the current target steady during navigation and editing. */
        if (server->home_view != HOME_TILES ||
            server->active_is_keyboard || server->pointer_on_cell ||
            server->selected_rank != 0 || server->prompt_active) {
            spiral_refresh_widgets(server);
        } else {
            spiral_refresh_and_rank(server);
        }
    } else if (server->app_visible && server->app.input_mode == AINPUT_NONE &&
               (server->app.kind == SPIRAL_APP_CLOCK || server->app.kind == SPIRAL_APP_SYSTEM ||
                server->app.kind == SPIRAL_APP_NETWORK || server->app.kind == SPIRAL_APP_MEDIA)) {
        spiral_refresh_widgets(server);
        spiral_apps_refresh(&server->app, &server->cfg, &server->widgets);
        spiral_redraw(server);
    }

    wl_event_source_timer_update(server->refresh_timer, 2000);
    return 0;
}

static int handle_save_timer(void *data) {
    struct spiral_server *server = data;
    spiral_maybe_auto_add_apps(server, false);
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
    if (server->cfg.save_notifications)
        spiral_db_load_notifications(&server->notify, server->cfg.state_path);
    else
        spiral_db_save_notifications(&server->notify, server->cfg.state_path, false);
    server->auth_fd = -1;
    wl_list_init(&server->layers);
    spiral_learner_init(&server->learner, &server->cfg);
    spiral_learner_load(&server->learner, server->cfg.state_path);
    spiral_maybe_auto_add_apps(server, true);
    spiral_refresh_and_rank(server);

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
    spiral_gpu_init(server, compositor);
    wlr_subcompositor_create(server->wl_display);
    wlr_data_device_manager_create(server->wl_display);
    wlr_primary_selection_v1_device_manager_create(server->wl_display);
    /* Clipboard managers use the clipboard without focus; older ones need the wlr version. */
    wlr_ext_data_control_manager_v1_create(server->wl_display, 1);
    wlr_data_control_manager_v1_create(server->wl_display);

    spiral_output_init(server);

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
    server->ime_tree = wlr_scene_tree_create(&server->scene->tree);
    server->toast_tree = wlr_scene_tree_create(&server->scene->tree);
    server->drag_tree = wlr_scene_tree_create(&server->scene->tree);
    server->lock_tree = wlr_scene_tree_create(&server->scene->tree);
    static const float black[4] = {0, 0, 0, 1};
    server->lock_rect = wlr_scene_rect_create(server->lock_tree, 0, 0, black);
    if (!server->lock_rect) return -1;
    wlr_scene_node_set_enabled(&server->lock_tree->node, false);
    server->idle_inhibit = wlr_idle_inhibit_v1_create(server->wl_display);
    if (!server->idle_inhibit) return -1;

    if (spiral_window_init(server)) return -1;
    if (spiral_capture_init(server)) return -1;

    spiral_seat_init(server);
    spiral_power_init(server);
    spiral_switcher_init(server);
    spiral_ime_init(server);

    const char *socket = wl_display_add_socket_auto(server->wl_display);
    if (!socket) return -1;
    safe_copy(server->socket_name, sizeof(server->socket_name), socket);
    setenv("WAYLAND_DISPLAY", socket, 1);
    spiral_xwayland_init(server, compositor);
    spiral_session_export_env(server->session != NULL);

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
        spiral_record_focus_dwell(server, server->focused);
    }
    spiral_learner_save(&server->learner, server->cfg.state_path);
    if (server->notify.dirty)
        spiral_db_save_notifications(&server->notify, server->cfg.state_path,
                                     server->cfg.save_notifications);
    spiral_llm_destroy(&server->llm);
    spiral_weather_finish(&server->weather);
    spiral_ui_clear_wallpaper_cache();

    spiral_switcher_finish(server);
    spiral_power_finish(server);
    spiral_mediakeys_finish(server);
    spiral_gpu_finish(server);
    spiral_capture_finish(server);
    spiral_bus_finish(server);
    spiral_toast_finish(server);
    spiral_lock_finish(server);
    spiral_xwayland_finish(server);
    if (server->child_timer) wl_event_source_remove(server->child_timer);
    if (server->refresh_timer) wl_event_source_remove(server->refresh_timer);
    if (server->save_timer) wl_event_source_remove(server->save_timer);
    if (server->wl_display) wl_display_destroy_clients(server->wl_display);
    spiral_ime_finish(server);
    spiral_seat_finish(server);
    spiral_window_finish(server);
    spiral_layer_finish(server);
    spiral_output_finish(server);
    if (server->scene) wlr_scene_node_destroy(&server->scene->tree.node);
    if (server->wl_display) wl_display_destroy(server->wl_display);
}
