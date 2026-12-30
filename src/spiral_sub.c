#include "spiral_internal.h"
#include "spiral_render.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Ignore activation just after the confirmation appears, so a click or Enter
 * already on its way to a Home tile cannot confirm an action. */
#define ARM_DELAY_MS 500

static int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int spiral_sub_count(const struct spiral_server *server) {
    if (server->home_view == HOME_WHY) return 1 + (int)server->why_reason_count;
    if (server->home_view == HOME_CONFIRM) return 2 + (int)server->action_count;
    return 0;
}

static void compute_layout(struct spiral_server *server, int width, int height) {
    /* Small fixed cells would cut off what is being confirmed. */
    int size = server->cfg.cell_size;
    if (size > 0 && size < 160) size = 0;
    spiral_layout_ui(&server->layout, spiral_sub_count(server), width, height,
                     size, server->cfg.cell_shrink, server->cfg.cell_gap);
}

static void open_view(struct spiral_server *server, enum spiral_home_view view) {
    server->home_view = view;
    server->sub_rank = 0;
    server->active_is_keyboard = false;
    server->pointer_on_cell = false;
    server->pending_g = false;
    struct spiral_output *out = spiral_primary_output(server);
    if (out && out->width > 0 && out->height > 0) compute_layout(server, out->width, out->height);
    spiral_redraw(server);
}

void spiral_sub_close(struct spiral_server *server) {
    if (server->home_view == HOME_TILES) return;
    bool why = server->home_view == HOME_WHY;
    server->home_view = HOME_TILES;
    server->action_count = 0;
    server->pending_g = false;
    server->pointer_on_cell = false;
    /* Keep the same widget selected even if the order moved meanwhile. */
    for (int i = 0; why && i < spiral_visible_count(server); i++) {
        if (server->learner.ordered_indices[i] == server->why_widget_idx) server->selected_rank = i;
    }
    spiral_redraw(server);
}

void spiral_why_open(struct spiral_server *server, int widget_idx) {
    if (server->locked || !server->home_visible) return;
    struct spiral_score score;
    if (!spiral_learner_score(&server->learner, &server->cfg, &server->widgets,
                              (size_t)widget_idx, time(NULL), &score)) return;
    server->why_widget_idx = widget_idx;
    server->why_reason_count = spiral_learner_explain(&score, &server->cfg, &server->widgets,
                                                      (size_t)widget_idx, server->why_reasons,
                                                      SPIRAL_MAX_REASONS);
    open_view(server, HOME_WHY);
}

static size_t scan_apps(struct spiral_desktop_entry **apps) {
    *apps = calloc(SPIRAL_APP_MAX_DESKTOP, sizeof(**apps));
    return *apps ? spiral_desktop_scan(*apps, SPIRAL_APP_MAX_DESKTOP) : 0;
}

void spiral_actions_offer(struct spiral_server *server, const struct spiral_llm_response *res) {
    if (!res->prompt_id || res->prompt_id != server->actions_prompt_id) return;
    server->actions_prompt_id = 0;
    if (!res->action_count || server->locked || !server->home_visible ||
        server->settings_visible || server->app_visible || server->prompt_active ||
        server->search.active) return;

    struct spiral_desktop_entry *apps = NULL;
    size_t app_count = scan_apps(&apps);
    struct spiral_action valid[SPIRAL_MAX_ACTIONS];
    size_t n = spiral_actions_validate_all(&server->cfg, apps, app_count,
                                           res->actions, res->action_count, valid);
    free(apps);
    if (!n) return;
    spiral_sub_close(server);
    memcpy(server->actions, valid, n * sizeof(valid[0]));
    server->action_count = n;
    spiral_actions_clean_text(server->actions_summary, sizeof(server->actions_summary),
                              res->insight[0] ? res->insight : "Suggested actions");
    server->actions_armed_ms = monotonic_ms() + ARM_DELAY_MS;
    open_view(server, HOME_CONFIRM);
}

static void apply_setting(struct spiral_server *server, const struct spiral_action *a) {
    struct spiral_settings *s = &server->settings;
    spiral_settings_rebuild(s, &server->cfg);
    for (size_t i = 0; i < s->item_count; i++) {
        if ((int)s->items[i].field != a->field) continue;
        s->editing = true;
        s->edit_item_idx = (int)i;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%s", a->value);
        unsigned chg = spiral_settings_commit_edit(s, &server->cfg);
        bool failed = s->status_is_error;
        spiral_apply_settings_changes(server, chg);
        if (failed) spiral_toast_message(server, "Spiral AI", "Could not save the setting.", true);
        return;
    }
}

void spiral_sub_activate(struct spiral_server *server, int rank) {
    if (server->locked || !server->home_visible || server->home_view != HOME_CONFIRM) return;
    if (rank <= 0 || rank > (int)server->action_count + 1) return;
    if (monotonic_ms() < server->actions_armed_ms) return;
    if (rank == (int)server->action_count + 1) {
        spiral_sub_close(server);
        return;
    }

    /* Check again: the config or installed apps may have changed since. */
    struct spiral_action shown = server->actions[rank - 1], now;
    struct spiral_desktop_entry *apps = NULL;
    size_t app_count = scan_apps(&apps);
    bool ok = spiral_actions_validate(&server->cfg, apps, app_count, &shown.proposal, &now) &&
              !strcmp(now.label, shown.label) && !strcmp(now.exec, shown.exec);
    free(apps);
    spiral_sub_close(server);
    if (!ok) {
        spiral_toast_message(server, "Spiral AI", "That action no longer applies.", true);
        return;
    }
    switch (now.proposal.type) {
    case SPIRAL_ACTION_OPEN_WIDGET:
        spiral_activate_widget_cell(server, now.widget_idx);
        break;
    case SPIRAL_ACTION_OPEN_APP:
        spiral_launch_app(server, now.exec);
        break;
    case SPIRAL_ACTION_SET_SETTING:
        apply_setting(server, &now);
        break;
    }
}

struct wlr_buffer *spiral_sub_render(struct spiral_server *server, int width, int height) {
    struct spiral_screen_spec screen;
    if (server->home_view == HOME_WHY) {
        int rank = 0;
        for (int i = 0; i < server->learner.ranked_count; i++) {
            if (server->learner.ordered_indices[i] == server->why_widget_idx) rank = i;
        }
        spiral_why_build_screen(&server->cfg, server->why_widget_idx, rank,
                                server->learner.ranked_count, server->why_reasons,
                                server->why_reason_count, &screen);
    } else {
        spiral_actions_build_screen(server->actions, server->action_count,
                                    server->actions_summary, &screen);
    }
    compute_layout(server, width, height);
    screen.selected_rank = server->sub_rank;
    screen.active_is_keyboard = server->active_is_keyboard;
    /* Digits do nothing here, so show no keycaps. */
    struct spiral_config cfg = server->cfg;
    cfg.show_numbers = false;
    return spiral_render_screen_buffer(width, height, &cfg, &server->layout, &screen);
}
