#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_primary_selection.h>
#include "spiral_internal.h"
#include "spiral_input.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <wlr/util/log.h>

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

void spiral_toast_bad_keymap(struct spiral_server *server) {
    spiral_toast_message(server, "Keyboard config invalid", "Using the default keymap.", true);
}

/* Apply the [input] keymap and key repeat settings to one keyboard.
 * Returns false if a fallback keymap had to be used. */
bool spiral_configure_keyboard(struct spiral_server *server, struct wlr_keyboard *wlr_kb) {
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

/* Client surface under the pointer: windows, popups and layer surfaces.
 * Spiral's own buffers are not surfaces, so they shield what is behind them. */
struct wlr_surface *surface_under_cursor(struct spiral_server *server,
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

    if (server->switcher.visible) {
        spiral_switcher_motion(server);
        return;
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
            spiral_redraw(server);
        } else if (rank < 0 && app->pointer_on_cell && !app->active_is_keyboard) {
            app->selected_rank = 0;
            app->pointer_on_cell = false;
            spiral_redraw(server);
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
            spiral_redraw(server);
        } else if (rank < 0 && st->pointer_on_cell && !st->active_is_keyboard) {
            st->selected_rank = 0;
            st->pointer_on_cell = false;
            spiral_redraw(server);
        }
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, rank >= 0 ? "pointer" : "default");
        return;
    }

    if (server->home_visible) {
        double x = server->cursor->x, y = server->cursor->y;
        if (server->prompt_active) return;
        if (server->home_view != HOME_TILES) {
            int sub = spiral_hit_test(&server->layout, x, y);
            if (sub >= spiral_sub_count(server)) sub = -1;
            if (sub >= 0 && (sub != server->sub_rank || server->active_is_keyboard)) {
                server->sub_rank = sub;
                server->active_is_keyboard = false;
                spiral_redraw(server);
            }
            wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, sub > 0 ? "pointer" : "default");
            return;
        }
        int rank = spiral_hit_test(&server->layout, x, y);
        if (rank >= spiral_visible_count(server)) rank = -1;
        if (rank >= 0 && (rank != server->selected_rank || server->active_is_keyboard))
            spiral_select_rank(server, rank, false);
        if (rank < 0 && server->pointer_on_cell && !server->active_is_keyboard) {
            server->selected_rank = 0;
            spiral_redraw(server);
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
    spiral_power_wake(server);
    double dx = ev->delta_x, dy = ev->delta_y;
    if (!spiral_pointer_motion(server, ev->time_msec, &dx, &dy, ev->unaccel_dx, ev->unaccel_dy))
        return; /* pointer locked */
    wlr_cursor_move(server->cursor, &ev->pointer->base, dx, dy);
    process_cursor_motion(server, ev->time_msec);
    spiral_pointer_update(server);
}

static void handle_cursor_motion_absolute(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_motion_absolute);
    struct wlr_pointer_motion_absolute_event *ev = data;
    note_user_activity(server);
    spiral_power_wake(server);
    double lx, ly;
    wlr_cursor_absolute_to_layout_coords(server->cursor, &ev->pointer->base, ev->x, ev->y, &lx, &ly);
    double dx = lx - server->cursor->x, dy = ly - server->cursor->y;
    if (!spiral_pointer_motion(server, ev->time_msec, &dx, &dy, dx, dy)) return;
    wlr_cursor_move(server->cursor, &ev->pointer->base, dx, dy);
    process_cursor_motion(server, ev->time_msec);
    spiral_pointer_update(server);
}

static void handle_cursor_button(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_button);
    struct wlr_pointer_button_event *ev = data;
    if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED) server->launch_session = 0;
    note_user_activity(server);

    bool pressed = ev->state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (pressed && spiral_power_wake(server)) {
        spiral_power_swallow(server, ev->button, true);
        return;
    }
    if (!pressed && spiral_power_release(server, ev->button, true)) return;
    if (server->locked) {
        /* Finish a press from before the lock. No surface has focus, so no client sees it. */
        if (!pressed && server->seat->pointer_state.button_count > 0)
            wlr_seat_pointer_notify_button(server->seat, ev->time_msec, ev->button, ev->state);
        return;
    }
    /* A locked cursor is hidden, so a click cannot be meant for the popup. */
    if (pressed && !spiral_pointer_locked(server) &&
        spiral_toast_click(server, server->cursor->x, server->cursor->y, ev->button == BTN_RIGHT)) return;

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
        /* Picking a candidate must not move focus away from the text field. */
        if (clicked != server->layer_focus &&
            !(root && wlr_input_popup_surface_v2_try_from_wlr_surface(root)) &&
            !(server->layer_focus && spiral_layer_takes_keyboard(server->layer_focus))) {
            server->layer_focus = clicked;
            spiral_restore_keyboard_focus(server);
        }
    }
    /* A release follows its press to the client even if the pointer moved off. */
    if (surface || spiral_pointer_locked(server) ||
        (!pressed && server->seat->pointer_state.button_count > 0)) {
        wlr_seat_pointer_notify_button(server->seat, ev->time_msec, ev->button, ev->state);
        return;
    }

    if (server->switcher.visible) {
        if (pressed) spiral_switcher_click(server, ev->button);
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
                    spiral_apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, rank));
                } else if (rank == 0) {
                    app->input_mode = AINPUT_NONE;
                    if (app->cell_count > 1) app->selected_rank = 1;
                    spiral_redraw(server);
                } else {
                    spiral_apps_clear_search(app, &server->cfg, &server->widgets);
                    spiral_redraw(server);
                }
            }
            return;
        }
        if (app->input_mode != AINPUT_NONE) {
            if (ev->button == BTN_LEFT) {
                if (rank == 0) spiral_apply_app_result(server, spiral_apps_commit_input(app, &server->cfg, &server->widgets));
                else {
                    spiral_apps_cancel_input(app);
                    spiral_redraw(server);
                }
            }
            return;
        }
        if (rank < 0) {
            if (ev->button == BTN_LEFT) {
                spiral_apply_app_result(server, spiral_apps_back(app, &server->cfg, &server->widgets));
            }
            return;
        }
        app->selected_rank = rank;
        app->pointer_on_cell = true;
        app->active_is_keyboard = false;
        if (ev->button == BTN_LEFT) {
            spiral_apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, rank));
        } else if (ev->button == BTN_RIGHT || ev->button == BTN_MIDDLE) {
            spiral_apply_app_result(server, spiral_apps_secondary_rank(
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
                if (rank == 0) spiral_apply_settings_changes(server, spiral_settings_commit_edit(st, &server->cfg));
                else {
                    spiral_settings_cancel_edit(st);
                    spiral_redraw(server);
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
                    spiral_apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, rank));
                } else if (rank == 0) {
                    st->search_active = false;
                    if (st->cell_count > 1) st->selected_rank = 1;
                    spiral_redraw(server);
                } else {
                    spiral_settings_clear_search(st, &server->cfg);
                    spiral_redraw(server);
                }
            }
            return;
        }
        if (rank < 0) {
            if (ev->button == BTN_LEFT) {
                spiral_apply_settings_changes(server, spiral_settings_back(st, &server->cfg));
            }
            return;
        }
        st->selected_rank = rank;
        st->pointer_on_cell = true;
        st->active_is_keyboard = false;
        if (ev->button == BTN_LEFT) {
            spiral_apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, rank));
        } else if (ev->button == BTN_RIGHT || ev->button == BTN_MIDDLE) {
            spiral_apply_settings_changes(server, spiral_settings_step_rank(
                st, &server->cfg, rank, ev->button == BTN_RIGHT ? +1 : -1));
        }
        return;
    }

    if (server->home_visible) {
        if (ev->state != WL_POINTER_BUTTON_STATE_PRESSED) return;
        double x = server->cursor->x, y = server->cursor->y;
        int rank = spiral_hit_test(&server->layout, x, y);
        if (server->home_view != HOME_TILES) {
            if (ev->button != BTN_LEFT) return;
            if (rank < 0 || rank >= spiral_sub_count(server)) {
                spiral_sub_close(server);
                spiral_redraw(server);
            } else {
                spiral_sub_activate(server, rank);
            }
            return;
        }
        if (server->prompt_active) {
            if (ev->button == BTN_LEFT) {
                if (rank == 0) spiral_apply_prompt(server);
                else spiral_set_prompt(server, false);
            }
            return;
        }
        if (server->search.active) {
            if (ev->button == BTN_LEFT) {
                if (rank > 0 && rank < server->search.cell_count) {
                    spiral_activate_search_rank(server, rank);
                } else if (rank == 0) {
                    server->search.typing = true;
                    spiral_redraw(server);
                } else {
                    spiral_search_close(&server->search);
                    spiral_redraw(server);
                }
            }
            return;
        }
        if (server->prompt_feedback[0] && ev->button == BTN_LEFT && rank <= 0) {
            if (rank == 0) spiral_set_prompt(server, true);
            else {
                spiral_clear_prompt_feedback(server);
                spiral_redraw(server);
            }
            return;
        }
        if (rank < 0 || rank >= spiral_visible_count(server)) return;
        int idx = server->learner.ordered_indices[rank];
        spiral_select_rank(server, rank, false);
        server->pointer_on_cell = true;
        if (ev->button == BTN_LEFT) spiral_activate_widget_cell(server, idx);
        else if (ev->button == BTN_RIGHT || ev->button == BTN_MIDDLE)
            spiral_adjust_priority(server, idx, ev->button == BTN_RIGHT);
        return;
    }
}

static void handle_cursor_axis(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_axis);
    struct wlr_pointer_axis_event *ev = data;
    note_user_activity(server);
    if (spiral_power_wake(server) || server->locked) return;
    double sx = 0, sy = 0;
    if (surface_under_cursor(server, &sx, &sy) || spiral_pointer_locked(server)) {
        double factor = spiral_pointer_scroll_factor(server, ev);
        wlr_seat_pointer_notify_axis(server->seat, ev->time_msec, ev->orientation,
                                     ev->delta * factor, (int32_t)lround(ev->delta_discrete * factor),
                                     ev->source,
                                     ev->relative_direction);
    }
}

static void handle_cursor_frame(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, cursor_frame);
    (void)data;
    wlr_seat_pointer_notify_frame(server->seat);
}

static void handle_keyboard_modifiers(struct wl_listener *listener, void *data) {
    struct spiral_keyboard *kb = wl_container_of(listener, kb, modifiers);
    (void)data;
    if (!spiral_ime_modifiers(kb->server, kb->wlr_keyboard)) {
        wlr_seat_set_keyboard(kb->server->seat, kb->wlr_keyboard);
        wlr_seat_keyboard_notify_modifiers(kb->server->seat, &kb->wlr_keyboard->modifiers);
    }
    spiral_switcher_modifiers(kb->server, kb->wlr_keyboard);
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
    bool swallowed = spiral_switcher_unswallow_key(server, ev->keycode);
    if (ev->state == WL_KEYBOARD_KEY_STATE_RELEASED) handled = swallowed;
    if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        server->launch_session = 0;
        note_user_activity(server);
        if (spiral_power_wake(server)) {
            spiral_power_swallow(server, ev->keycode, false);
            return;
        }
    } else if (spiral_power_release(server, ev->keycode, false)) {
        return;
    }
    if (spiral_mediakeys_key(server, kb, ev->keycode, ev->state == WL_KEYBOARD_KEY_STATE_PRESSED,
                             syms, nsyms)) return;
    if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        wlr_seat_set_keyboard(server->seat, kb->wlr_keyboard);
        for (int i = 0; i < nsyms; i++) {
            if (spiral_handle_keybinding(server, mods, ev->keycode, syms[i])) {
                handled = true;
                break;
            }
        }
    }

    /* A release goes to the input method if its press did. */
    uint8_t *held = &kb->ime_keys[(ev->keycode / 8) % SPIRAL_KEY_BYTES];
    uint8_t bit = 1 << (ev->keycode % 8);
    if (ev->state == WL_KEYBOARD_KEY_STATE_RELEASED && (*held & bit)) {
        *held &= ~bit;
        spiral_ime_send_key(server, kb->wlr_keyboard, ev);
        return;
    }

    if (!handled && !server->locked && (server->layer_focus || spiral_app_view(server))) {
        if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED && spiral_ime_grabbing(server)) {
            *held |= bit;
            spiral_ime_send_key(server, kb->wlr_keyboard, ev);
            return;
        }
        wlr_seat_set_keyboard(server->seat, kb->wlr_keyboard);
        wlr_seat_keyboard_notify_key(server->seat, ev->time_msec, ev->keycode, ev->state);
    }
}

static void handle_keyboard_destroy(struct wl_listener *listener, void *data) {
    struct spiral_keyboard *kb = wl_container_of(listener, kb, destroy);
    (void)data;
    spiral_mediakeys_keyboard_destroyed(kb->server, kb);
    if (kb->server->switcher.keyboard == kb->wlr_keyboard) spiral_switcher_cancel(kb->server);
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
        spiral_pointer_add_device(server, dev);
    } else if (dev->type == WLR_INPUT_DEVICE_KEYBOARD) {
        struct wlr_keyboard *wlr_kb = wlr_keyboard_from_input_device(dev);
        struct spiral_keyboard *kb = calloc(1, sizeof(*kb));
        kb->server = server;
        kb->wlr_keyboard = wlr_kb;

        if (!spiral_configure_keyboard(server, wlr_kb)) spiral_toast_bad_keymap(server);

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

void spiral_seat_init(struct spiral_server *server) {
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
    spiral_pointer_init(server);
}

void spiral_seat_finish(struct spiral_server *server) {
    spiral_pointer_finish(server);
    if (server->cursor) {
        wl_list_remove(&server->cursor_motion.link);
        wl_list_remove(&server->cursor_motion_absolute.link);
        wl_list_remove(&server->cursor_button.link);
        wl_list_remove(&server->cursor_axis.link);
        wl_list_remove(&server->cursor_frame.link);
        wlr_cursor_destroy(server->cursor);
    }
    if (server->cursor_mgr) wlr_xcursor_manager_destroy(server->cursor_mgr);
    if (server->seat) {
        wl_list_remove(&server->request_cursor.link);
        wl_list_remove(&server->request_set_selection.link);
        wl_list_remove(&server->request_set_primary_selection.link);
        wl_list_remove(&server->request_start_drag.link);
        wl_list_remove(&server->start_drag.link);
        wl_list_remove(&server->new_input.link);
    }
}
