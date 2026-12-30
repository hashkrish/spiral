#include <wlr/backend/session.h>
#include "spiral_internal.h"
#include "spiral_capture.h"

#include <string.h>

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

static void handle_search_key(struct spiral_server *server, uint32_t mods, xkb_keysym_t sym) {
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool super = (mods & WLR_MODIFIER_LOGO) != 0;
    struct spiral_universal_search *us = &server->search;

    if (us->typing) {
        server->pending_g = false;
        if (sym == XKB_KEY_Escape) {
            spiral_search_close(us);
            spiral_redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            if (us->selected_rank > 0 && us->selected_rank < us->cell_count) {
                spiral_activate_search_rank(server, us->selected_rank);
            } else {
                us->typing = true;
                spiral_redraw(server);
            }
        } else if (ctrl && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
            us->selected_rank = 0;
            us->active_is_keyboard = false;
            us->typing = true;
            spiral_redraw(server);
        } else if (ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
            int next = spiral_step_rank(us->cell_count, us->selected_rank, +1);
            if (next >= 0) {
                us->selected_rank = next;
                us->active_is_keyboard = (next > 0);
            }
            spiral_redraw(server);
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
            spiral_redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_search_backspace(us, &server->cfg, &server->settings);
            spiral_redraw(server);
        } else if (!ctrl && !alt && !super) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_search_append(us, &server->cfg, &server->settings, bytes);
                spiral_redraw(server);
            }
        }
        return;
    }

    if (ctrl && !alt && !super && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
        us->typing = true;
        us->selected_rank = 0;
        us->active_is_keyboard = false;
        spiral_redraw(server);
        return;
    }

    int next_rank = us->selected_rank;
    if (handle_spiral_nav_key(&us->layout, us->cell_count, us->selected_rank,
                              &server->pending_g, mods, sym, server->cfg.vim_keys, &next_rank)) {
        if (next_rank != us->selected_rank) {
            us->selected_rank = next_rank;
            us->pointer_on_cell = false;
            us->active_is_keyboard = true;
            spiral_redraw(server);
        }
        return;
    }
    if (sym == XKB_KEY_Escape) {
        spiral_search_close(us);
        spiral_redraw(server);
        return;
    }
    if (sym == XKB_KEY_slash && !ctrl && !alt && !super) {
        us->typing = true;
        spiral_redraw(server);
        return;
    }
    if (sym == XKB_KEY_question && !ctrl && !alt && !super) {
        spiral_search_close(us);
        spiral_set_prompt(server, true);
        return;
    }
    if (sym == XKB_KEY_Home) {
        us->selected_rank = 0;
        us->active_is_keyboard = false;
        spiral_redraw(server);
        return;
    }
    if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
        int target = (int)(sym - XKB_KEY_1);
        if (target < us->cell_count) spiral_activate_search_rank(server, target);
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
        (!ctrl && !alt && !super && sym == XKB_KEY_space)) {
        spiral_activate_search_rank(server, us->selected_rank);
        return;
    }
}

static void set_max_cells(struct spiral_server *server, int next) {
    next = spiral_normalize_max_cells(next);
    if (next != server->cfg.max_cells) {
        server->cfg.max_cells = next;
        if (server->selected_rank >= next) server->selected_rank = 0;
        server->pointer_on_cell = false;
        spiral_layout_ui(&server->layout, spiral_visible_count(server),
                         server->layout.output_w, server->layout.output_h,
                         server->cfg.cell_size, server->cfg.cell_shrink, server->cfg.cell_gap);
        spiral_redraw(server);
    }
}

static void change_max_cells(struct spiral_server *server, int delta) {
    int next = spiral_step_max_cells(server->cfg.max_cells, delta);
    set_max_cells(server, next);
}

static void handle_prompt_key(struct spiral_server *server, xkb_keysym_t sym) {
    if (sym == XKB_KEY_Escape) {
        spiral_set_prompt(server, false);
    } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        spiral_apply_prompt(server);
    } else if (sym == XKB_KEY_BackSpace) {
        if (!server->prompt_len) return;
        do {
            server->prompt_len--;
        } while (server->prompt_len && (server->prompt_buf[server->prompt_len] & 0xc0) == 0x80);
        server->prompt_buf[server->prompt_len] = '\0';
        spiral_redraw(server);
    } else {
        char bytes[8];
        int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
        if (len <= 0 || (unsigned char)bytes[0] < 32 || bytes[0] == 127) return;
        if (server->prompt_len + len >= sizeof(server->prompt_buf)) return;
        memcpy(server->prompt_buf + server->prompt_len, bytes, len + 1);
        server->prompt_len += len;
        spiral_redraw(server);
    }
}

static void handle_sub_key(struct spiral_server *server, uint32_t mods, xkb_keysym_t sym) {
    bool plain = !(mods & (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO));
    int count = spiral_sub_count(server);
    int next = server->sub_rank;
    if (handle_spiral_nav_key(&server->layout, count, server->sub_rank, &server->pending_g,
                              mods, sym, server->cfg.vim_keys, &next)) {
        if (next != server->sub_rank) {
            server->sub_rank = next;
            server->active_is_keyboard = true;
        }
    } else if (sym == XKB_KEY_Escape || sym == XKB_KEY_BackSpace ||
               (server->home_view == HOME_WHY && plain && sym == XKB_KEY_i)) {
        spiral_sub_close(server);
    } else if (sym == XKB_KEY_Home) {
        server->sub_rank = 0;
        server->active_is_keyboard = false;
    } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
               (plain && sym == XKB_KEY_space)) {
        /* No 1-9 here: a key meant for a Home tile must not confirm an action. */
        spiral_sub_activate(server, server->sub_rank);
        return;
    }
    spiral_redraw(server);
}

static void handle_settings_key(struct spiral_server *server, uint32_t mods, xkb_keysym_t sym) {
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    struct spiral_settings *st = &server->settings;

    if (ctrl && (sym == XKB_KEY_s || sym == XKB_KEY_S)) {
        server->pending_g = false;
        spiral_apply_settings_changes(server, spiral_settings_save(st, &server->cfg));
        return;
    }

    if (st->editing) {
        server->pending_g = false;
        if (sym == XKB_KEY_Escape) {
            spiral_settings_cancel_edit(st);
            spiral_redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            spiral_apply_settings_changes(server, spiral_settings_commit_edit(st, &server->cfg));
        } else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
            spiral_settings_step_edit(st, &server->cfg, sym == XKB_KEY_Right ? +1 : -1);
            spiral_redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_settings_edit_backspace(st);
            spiral_redraw(server);
        } else if (!ctrl) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_settings_edit_append(st, bytes);
                spiral_redraw(server);
            }
        }
        return;
    }

    if (st->search_active) {
        server->pending_g = false;
        if (sym == XKB_KEY_Escape) {
            spiral_settings_clear_search(st, &server->cfg);
            spiral_redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            if (st->selected_rank > 0 && st->selected_rank < st->cell_count) {
                st->search_active = false;
                spiral_apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, st->selected_rank));
            } else {
                st->search_active = true;
                spiral_redraw(server);
            }
        } else if (ctrl && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
            st->selected_rank = 0;
            st->active_is_keyboard = false;
            st->search_active = true;
            spiral_redraw(server);
        } else if (ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
            int next = spiral_step_rank(st->cell_count, st->selected_rank, +1);
            if (next >= 0) {
                st->selected_rank = next;
                st->active_is_keyboard = (next > 0);
            }
            spiral_redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_settings_search_backspace(st, &server->cfg);
            spiral_redraw(server);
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
            spiral_redraw(server);
        } else if (!ctrl) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_settings_search_append(st, &server->cfg, bytes);
                spiral_redraw(server);
            }
        }
        return;
    }

    if (ctrl && !(mods & (WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO)) &&
        st->search_query[0] != '\0' && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
        st->search_active = true;
        st->selected_rank = 0;
        st->active_is_keyboard = false;
        spiral_redraw(server);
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
            spiral_redraw(server);
        }
        return;
    }

    if (sym == XKB_KEY_slash) {
        spiral_settings_begin_search(st);
        spiral_redraw(server);
        return;
    }
    if (sym == XKB_KEY_Escape || sym == XKB_KEY_BackSpace) {
        spiral_apply_settings_changes(server, spiral_settings_back(st, &server->cfg));
        return;
    }
    if (sym == XKB_KEY_Home) {
        st->selected_rank = 0;
        st->pointer_on_cell = false;
        st->active_is_keyboard = false;
        spiral_redraw(server);
        return;
    }
    if (sym == XKB_KEY_plus || sym == XKB_KEY_equal || sym == XKB_KEY_bracketright) {
        spiral_apply_settings_changes(server, spiral_settings_step_rank(st, &server->cfg, rank, +1));
        return;
    }
    if (sym == XKB_KEY_minus || sym == XKB_KEY_underscore || sym == XKB_KEY_bracketleft) {
        spiral_apply_settings_changes(server, spiral_settings_step_rank(st, &server->cfg, rank, -1));
        return;
    }
    if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
        int target = (int)(sym - XKB_KEY_1);
        if (target < count) {
            spiral_apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, target));
        }
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) {
        spiral_apply_settings_changes(server, spiral_settings_activate_rank(st, &server->cfg, rank));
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
            spiral_redraw(server);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            if (app->input_mode == AINPUT_SEARCH) {
                if (app->selected_rank > 0 && app->selected_rank < app->cell_count) {
                    app->input_mode = AINPUT_NONE;
                    spiral_apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, app->selected_rank));
                } else {
                    spiral_redraw(server);
                }
            } else {
                spiral_apply_app_result(server, spiral_apps_commit_input(app, &server->cfg, &server->widgets));
            }
        } else if (app->input_mode == AINPUT_SEARCH && ctrl && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
            app->selected_rank = 0;
            app->active_is_keyboard = false;
            spiral_redraw(server);
        } else if (app->input_mode == AINPUT_SEARCH && ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
            int next = spiral_step_rank(app->cell_count, app->selected_rank, +1);
            if (next >= 0) {
                app->selected_rank = next;
                app->active_is_keyboard = (next > 0);
            }
            spiral_redraw(server);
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
            spiral_redraw(server);
        } else if (sym == XKB_KEY_BackSpace) {
            spiral_apps_input_backspace(app, &server->cfg, &server->widgets);
            spiral_redraw(server);
        } else if (!ctrl) {
            char bytes[8];
            int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
            if (len > 0 && (unsigned char)bytes[0] >= 32 && bytes[0] != 127) {
                spiral_apps_input_append(app, &server->cfg, &server->widgets, bytes);
                spiral_redraw(server);
            }
        }
        return;
    }

    if (ctrl && !alt && !super && app->search_query[0] != '\0' &&
        (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
        app->input_mode = AINPUT_SEARCH;
        app->selected_rank = 0;
        app->active_is_keyboard = false;
        spiral_redraw(server);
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
            spiral_redraw(server);
        }
        return;
    }

    if (sym == XKB_KEY_slash) {
        spiral_apps_begin_search(app);
        spiral_redraw(server);
        return;
    }
    if (sym == XKB_KEY_Escape || sym == XKB_KEY_BackSpace) {
        spiral_apply_app_result(server, spiral_apps_back(app, &server->cfg, &server->widgets));
        return;
    }
    if (sym == XKB_KEY_Home) {
        app->selected_rank = 0;
        app->pointer_on_cell = false;
        app->active_is_keyboard = false;
        spiral_redraw(server);
        return;
    }
    if (sym == XKB_KEY_plus || sym == XKB_KEY_equal || sym == XKB_KEY_bracketright) {
        spiral_apply_app_result(server, spiral_apps_secondary_rank(app, &server->cfg, &server->widgets, rank, false));
        return;
    }
    if (sym == XKB_KEY_minus || sym == XKB_KEY_underscore || sym == XKB_KEY_bracketleft ||
        (!ctrl && !alt && !super && (sym == XKB_KEY_d || sym == XKB_KEY_D))) {
        spiral_apply_app_result(server, spiral_apps_secondary_rank(app, &server->cfg, &server->widgets, rank, true));
        return;
    }
    if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
        int target = (int)(sym - XKB_KEY_1);
        if (target < count) {
            spiral_apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, target));
        }
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
        (!ctrl && !alt && !super && sym == XKB_KEY_space)) {
        spiral_apply_app_result(server, spiral_apps_activate_rank(app, &server->cfg, &server->widgets, rank));
        return;
    }
}

/* Keys while the Alt+Tab switcher is open. False lets the key through. */
static bool handle_switcher_key(struct spiral_server *server, uint32_t mods, uint32_t keycode,
                                xkb_keysym_t sym) {
    struct spiral_switcher *sw = &server->switcher;
    /* Modifiers, including AltGr, still reach clients. */
    if ((sym >= XKB_KEY_Shift_L && sym <= XKB_KEY_Hyper_R) ||
        sym == XKB_KEY_ISO_Level3_Shift || sym == XKB_KEY_Mode_switch) return false;

    /* Other global shortcuts drop the switcher and then act as usual. */
    bool shift_q = (mods & WLR_MODIFIER_SHIFT) && (sym == XKB_KEY_q || sym == XKB_KEY_Q);
    if ((mods & WLR_MODIFIER_LOGO) || server->layer_focus || shift_q || sym == XKB_KEY_F9 ||
        sym == XKB_KEY_comma || sym == XKB_KEY_g) {
        bool vim_g = sym == XKB_KEY_g && server->cfg.vim_keys && !(mods & WLR_MODIFIER_LOGO) &&
                     !server->layer_focus;
        if (!vim_g) {
            spiral_switcher_cancel(server);
            return false;
        }
    }

    spiral_switcher_swallow_key(server, keycode);
    int count = spiral_switcher_count(server);
    int rank = sw->rank;
    if (sym == XKB_KEY_Escape) {
        spiral_switcher_cancel(server);
    } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) {
        spiral_switcher_commit(server);
    } else if (sym == XKB_KEY_d || sym == XKB_KEY_D || sym == XKB_KEY_c || sym == XKB_KEY_C) {
        spiral_switcher_close_selected(server);
    } else if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
        if ((int)(sym - XKB_KEY_1) < count) {
            spiral_switcher_select(server, (int)(sym - XKB_KEY_1), true);
            spiral_switcher_commit(server);
        }
    } else if (sym == XKB_KEY_Home) {
        spiral_switcher_select(server, 0, true);
    } else {
        bool tab = sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab;
        /* Arrows need the layout, so put the spiral up first. */
        if (!tab) spiral_switcher_show_now(server);
        int next = rank;
        if ((tab || !sw->drag) &&
            handle_spiral_nav_key(&sw->layout, count, rank, &server->pending_g,
                                  mods & ~WLR_MODIFIER_ALT, sym, server->cfg.vim_keys, &next)) {
            spiral_switcher_select(server, next, true);
        }
    }
    return true;
}

bool spiral_handle_keybinding(struct spiral_server *server, uint32_t mods, uint32_t keycode,
                              xkb_keysym_t sym) {
    bool super = (mods & WLR_MODIFIER_LOGO) != 0;
    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool ctrl = (mods & WLR_MODIFIER_CTRL) != 0;
    bool shift = (mods & WLR_MODIFIER_SHIFT) != 0;

    /* Ctrl+Alt+F1..F12 switches TTY, ahead of any editor or app input */
    if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
        spiral_switcher_cancel(server);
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

    /* Screenshot (Print); Shift+Print is left for clients */
    if (sym == XKB_KEY_Print && !shift && !ctrl && !alt) {
        spiral_capture_screenshot(server);
        return true;
    }

    /* Lock the screen (Super+L or Ctrl+Alt+L) */
    if ((super || (ctrl && alt)) && !shift && (sym == XKB_KEY_l || sym == XKB_KEY_L)) {
        spiral_lock(server);
        return true;
    }

    /* Reload the config file (Super+Shift+R or Alt+Shift+R) */
    if ((super || alt) && !ctrl && shift && (sym == XKB_KEY_R || sym == XKB_KEY_r)) {
        spiral_reload_config(server);
        return true;
    }

    if (server->switcher.open && handle_switcher_key(server, mods, keycode, sym)) return true;

    /* A focused layer surface takes the keyboard; only Quit and Reload stay ours. */
    if (server->layer_focus &&
        !((super || alt) && shift && (sym == XKB_KEY_Q || sym == XKB_KEY_q))) {
        return false;
    }

    /* Window switcher; Super+Tab is left alone */
    if (alt && !super && !ctrl && (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab)) {
        spiral_switcher_swallow_key(server, keycode);
        spiral_switcher_open(server, shift || sym == XKB_KEY_ISO_Left_Tab);
        return true;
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
        if (server->settings_visible) spiral_show_home(server);
        else spiral_show_settings(server);
        return true;
    }

    /* Toggle Home spiral <-> focused app (closes Settings if open) */
    if (((super || alt) && (sym == XKB_KEY_g || sym == XKB_KEY_G)) ||
        (super && sym == XKB_KEY_space) ||
        sym == XKB_KEY_F9) {
        if (server->settings_visible || server->app_visible) {
            spiral_show_home(server);
        } else if (server->home_visible && server->focused && server->focused->mapped) {
            spiral_focus_toplevel(server, server->focused);
        } else {
            spiral_show_home(server);
        }
        return true;
    }

    if (super && !ctrl && !alt && (sym == XKB_KEY_n || sym == XKB_KEY_N)) {
        spiral_show_app(server, SPIRAL_APP_NOTIFICATIONS);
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
        spiral_tl_close(server->focused);
        return true;
    }

    /* Home-local shortcuts */
    if (server->home_visible) {
        if (server->home_view != HOME_TILES) {
            handle_sub_key(server, mods, sym);
            return true;
        }
        if (server->search.active) {
            handle_search_key(server, mods, sym);
            return true;
        }
        int count = spiral_visible_count(server);
        int rank = server->selected_rank;
        int next_rank = rank;
        if (handle_spiral_nav_key(&server->layout, count, rank, &server->pending_g,
                                  mods, sym, server->cfg.vim_keys, &next_rank)) {
            if (next_rank != rank) spiral_select_rank(server, next_rank, true);
            return true;
        }
        if (sym == XKB_KEY_Escape || sym == XKB_KEY_Home) {
            if (sym == XKB_KEY_Escape) spiral_clear_prompt_feedback(server);
            spiral_select_rank(server, 0, false);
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
            spiral_redraw(server);
            return true;
        }
        if (!ctrl && !alt && !super && sym == XKB_KEY_question) {
            spiral_set_prompt(server, true);
            return true;
        }
        if (sym == XKB_KEY_comma) {
            spiral_show_settings(server);
            return true;
        }
        if (shift && !ctrl && !alt && !super && (sym == XKB_KEY_L || sym == XKB_KEY_l)) {
            if (server->cfg.llm.provider == LLM_PROVIDER_NONE) return true;
            spiral_llm_request_sync(&server->llm, &server->cfg, &server->learner,
                                    &server->widgets, NULL);
            server->last_llm_sync = time(NULL);
            spiral_redraw(server);
            return true;
        }
        if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
            rank = (int)(sym - XKB_KEY_1);
            if (rank == 0 && server->prompt_feedback[0]) spiral_set_prompt(server, true);
            else if (rank < count) spiral_activate_widget_cell(server, server->learner.ordered_indices[rank]);
            return true;
        }
        if (rank < 0 || rank >= count) return false;
        int idx = server->learner.ordered_indices[rank];
        if (!ctrl && !alt && !super && sym == XKB_KEY_i) {
            spiral_why_open(server, idx);
            return true;
        }
        if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
            (!ctrl && !alt && !super && sym == XKB_KEY_space)) {
            if (rank == 0 && server->prompt_feedback[0]) spiral_set_prompt(server, true);
            else spiral_activate_widget_cell(server, idx);
            return true;
        }
        bool pin = !ctrl && !alt && !super && (sym == XKB_KEY_p || sym == XKB_KEY_P);
        if (pin || (!ctrl && !alt && !super && (sym == XKB_KEY_d || sym == XKB_KEY_D))) {
            spiral_adjust_priority(server, idx, pin);
            return true;
        }
    }

    return false;
}
