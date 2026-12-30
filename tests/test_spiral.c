#include "spiral_osd.h"
#include "spiral_apps.h"
#include "spiral_config.h"
#include "spiral_db.h"
#include "spiral_input.h"
#include "spiral_layout.h"
#include "spiral_llm.h"
#include "spiral_notify.h"
#include "spiral_learner.h"
#include "spiral_actions.h"
#include <json-c/json.h>
#include "spiral_search.h"
#include "spiral_session.h"
#include "spiral_settings.h"
#include "spiral_shot_path.h"
#include "spiral_switcher.h"
#include "spiral_weather.h"
#include "spiral_widgets.h"

#include <assert.h>
#include <math.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void assert_spiral_invariants(const struct spiral_layout *l, int min_gap) {
    assert(l->cell_count > 0);
    assert(l->bounds_x >= 0 && l->bounds_y >= 0);
    assert(l->bounds_x + l->bounds_w <= l->output_w);
    assert(l->bounds_y + l->bounds_h <= l->output_h);
    assert(abs(l->output_w - l->rects[0].w - 2 * l->rects[0].x) <= 1);

    for (int i = 0; i < l->cell_count; i++) {
        const struct spiral_rect *a = &l->rects[i];
        assert(a->w == a->h && a->w > 0);
        assert(a->x >= l->bounds_x && a->y >= l->bounds_y);
        assert(a->x + a->w <= l->bounds_x + l->bounds_w);
        assert(a->y + a->h <= l->bounds_y + l->bounds_h);
        for (int j = i + 1; j < l->cell_count; j++) {
            const struct spiral_rect *b = &l->rects[j];
            bool sep = (a->x >= b->x + b->w + min_gap) || (b->x >= a->x + a->w + min_gap) ||
                       (a->y >= b->y + b->h + min_gap) || (b->y >= a->y + a->h + min_gap);
            assert(sep);
        }
    }

    if (l->cell_count >= 2) {
        double cx0 = l->rects[0].x + l->rects[0].w * 0.5;
        double cy0 = l->rects[0].y + l->rects[0].h * 0.5;
        double prev_theta = 0.0;
        double prev_r = 0.0;
        for (int i = 1; i < l->cell_count; i++) {
            double dx = (l->rects[i].x + l->rects[i].w * 0.5) - cx0;
            double dy = cy0 - (l->rects[i].y + l->rects[i].h * 0.5); /* screen Y down -> CCW up */
            double r = hypot(dx, dy);
            double theta = atan2(dy, dx);
            if (i == 1) {
                assert(dx > 0.0 && fabs(dy) <= 1.0);
                theta = 0.0;
            } else {
                while (theta <= prev_theta) theta += 2.0 * M_PI;
                assert(theta > prev_theta);
                assert(r + 1.5 >= prev_r);
            }
            prev_theta = theta;
            prev_r = r;
        }
    }
}

static void test_max_cells(void) {
    assert(spiral_normalize_max_cells(0) == 9);
    assert(spiral_normalize_max_cells(-5) == 9);
    assert(spiral_normalize_max_cells(9) == 9);
    assert(spiral_normalize_max_cells(16) == 16);
    assert(spiral_normalize_max_cells(25) == 25);
    assert(spiral_normalize_max_cells(120) == SPIRAL_MAX_CELLS);

    assert(spiral_step_max_cells(9, -1) == 9);
    assert(spiral_step_max_cells(9, +1) == 25);
    assert(spiral_step_max_cells(25, +1) == 49);
    assert(spiral_step_max_cells(49, +1) == 81);
    assert(spiral_step_max_cells(81, +1) == 81);
    assert(spiral_step_max_cells(30, -1) == 25);
    assert(spiral_step_max_cells(30, +1) == 49);
    printf("PASS: test_max_cells\n");
}

static void test_layout_hit_test(void) {
    struct spiral_layout layout;
    spiral_compute_layout(&layout, 9, 1280, 800, 44, 42, 0, 0.0, -1);
    assert(layout.cell_count == 9);
    assert(layout.cell_size > 100);
    assert_spiral_invariants(&layout, layout.gap);

    for (int i = 0; i < layout.cell_count; i++) {
        const struct spiral_rect *rc = &layout.rects[i];
        assert(rc->w == rc->h); /* Square cells */
        int hit = spiral_hit_test(&layout, rc->x + rc->w * 0.5, rc->y + rc->h * 0.5);
        assert(hit == i);
    }
    assert(spiral_hit_test(&layout, 2, 2) == -1);
    printf("PASS: test_layout_hit_test\n");
}

static void test_centered_spiral(void) {
    const int screens[][2] = {{1280, 800}, {1920, 1080}, {390, 700}, {640, 360}};
    const int counts[] = { 9, 16, 25, 49, 81 };
    for (size_t s = 0; s < sizeof(screens) / sizeof(screens[0]); s++) {
        for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {
            struct spiral_layout l = {0};
            spiral_layout_ui(&l, counts[c], screens[s][0], screens[s][1], 0, 0.0, -1);
            assert(l.bounds_x >= 0 && l.bounds_y > 0);
            assert(l.bounds_x + l.bounds_w <= l.output_w);
            assert(l.bounds_y + l.bounds_h <= l.output_h);
            assert(abs(l.output_w - l.rects[0].w - 2 * l.rects[0].x) <= 1);
            assert(abs(l.output_h - l.rects[0].h - 2 * l.rects[0].y) <= 1);
            assert_spiral_invariants(&l, l.gap);
            assert(spiral_hit_test(&l, l.bounds_x, l.bounds_y - 1) == -1);
            assert(spiral_hit_test(&l, l.bounds_x, l.bounds_y + l.bounds_h) == -1);
            for (int i = 0; i < l.cell_count; i++) {
                struct spiral_rect r = l.rects[i];
                assert(r.w == r.h && r.w > 0);
                assert(spiral_hit_test(&l, r.x + r.w / 2, r.y + r.h / 2) == i);
            }
        }
    }
    printf("PASS: test_centered_spiral\n");
}

static void test_sparse_spiral(void) {
    struct spiral_layout l;
    spiral_layout_ui(&l, 9, 1280, 800, 0, 0.0, -1);
    assert(spiral_move_rank(&l, 0, 0, 1, 0) == -1);
    assert(spiral_move_rank(&l, 1, 0, 0, 1) == 0);
    assert(spiral_move_rank(&l, 9, 0, 0, 1) == 1);
    assert(spiral_move_rank(&l, 9, 0, -1, 0) == 3);
    assert(spiral_move_rank(&l, 9, 0, 0, -1) == 5);
    assert(spiral_move_rank(&l, 9, 0, 1, 0) == 7);
    assert(spiral_move_rank(&l, 9, 1, 0, 1) == 5);
    assert(spiral_move_rank(&l, 9, 5, 0, -1) == 1);
    assert(spiral_move_rank(&l, 9, 3, -1, 0) == 7);

    /* Exact active-count spiral stays compact for sparse/filtered views (e.g. search = 2 cells) */
    spiral_layout_ui(&l, 2, 1280, 800, 0, 0.04, -1);
    assert(l.cell_count == 2);
    assert(l.cell_size <= 220 && l.cell_size >= 100);
    assert_spiral_invariants(&l, l.gap);

    struct spiral_config cfg;
    struct spiral_learner learner;
    spiral_config_init_defaults(&cfg);
    for (size_t i = 0; i < cfg.widget_count; i++) cfg.widgets[i].enabled = i == 4;
    spiral_learner_init(&learner, &cfg);
    spiral_learner_rank(&learner, &cfg, NULL, time(NULL));
    assert(learner.ranked_count == 1 && learner.ordered_indices[0] == 4);
    cfg.widgets[4].enabled = false;
    spiral_learner_rank(&learner, &cfg, NULL, time(NULL));
    assert(learner.ranked_count == 0);
    printf("PASS: test_sparse_spiral\n");
}

static void test_learner_ranking_and_persistence(void) {
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    assert(cfg.widget_count == 13);

    struct spiral_widget_store widgets;
    spiral_widgets_init(&widgets);
    spiral_widgets_refresh(&widgets, &cfg, NULL, 0);

    struct spiral_learner l;
    spiral_learner_init(&l, &cfg);
    time_t now = time(NULL);

    /* Pin weather (index 9) -> should move to center rank 0 */
    int weather_idx = -1;
    for (size_t i = 0; i < cfg.widget_count; i++) {
        if (strcmp(cfg.widgets[i].id, "weather") == 0) weather_idx = (int)i;
    }
    assert(weather_idx >= 0);

    spiral_learner_toggle_pin(&l, (size_t)weather_idx, now);
    spiral_learner_record_click(&l, (size_t)weather_idx, now);
    spiral_learner_record_dwell(&l, (size_t)weather_idx, 120.0, now);
    spiral_learner_rank(&l, &cfg, &widgets, now);
    assert(l.ordered_indices[0] == weather_idx);

    /* Apply prompt for music -> should boost media */
    spiral_learner_toggle_pin(&l, (size_t)weather_idx, now); /* unpin */
    spiral_learner_apply_prompt(&l, &cfg, "music & relax", now);
    spiral_learner_rank(&l, &cfg, &widgets, now);
    assert(l.total_interactions >= 2);

    /* Save & reload via SQLite3 DB */
    char tmp[] = "/tmp/spiral_test_learner.db";
    char tmp_wal[] = "/tmp/spiral_test_learner.db-wal";
    char tmp_shm[] = "/tmp/spiral_test_learner.db-shm";
    unlink(tmp); unlink(tmp_wal); unlink(tmp_shm);

    int term_idx = -1, notes_idx = -1;
    for (size_t i = 0; i < cfg.widget_count; i++) {
        if (strcmp(cfg.widgets[i].id, "terminal") == 0) term_idx = (int)i;
        if (strcmp(cfg.widgets[i].id, "notes") == 0) notes_idx = (int)i;
    }
    assert(term_idx >= 0 && notes_idx >= 0);

    /* Transitions, app focus, idle, search choice, and dismiss penalty */
    spiral_learner_record_click(&l, (size_t)term_idx, now);
    spiral_learner_record_click(&l, (size_t)notes_idx, now);
    spiral_learner_record_click(&l, (size_t)term_idx, now);
    spiral_learner_record_focus(&l, term_idx, "foot", "nvim main.c", now);
    spiral_learner_record_app_dwell(&l, term_idx, "foot", "nvim main.c", 45.0, now);
    spiral_learner_record_idle(&l, true, 125, now);
    spiral_learner_record_idle(&l, false, 180, now);
    spiral_learner_record_search_select(&l, "term", "widget", "terminal", "Terminal", term_idx, now);
    spiral_learner_record_search_select(&l, "term", "widget", "terminal", "Terminal", term_idx, now);
    assert(spiral_learner_search_boost(&l, "widget", "terminal") == 30);

    spiral_learner_rank(&l, &cfg, &widgets, now);
    double notes_before = l.stats[notes_idx].local_score;
    spiral_learner_demote(&l, (size_t)notes_idx, now);
    spiral_learner_demote(&l, (size_t)notes_idx, now); /* toggle pinned back to 0, dismisses = 2 */
    assert(l.stats[notes_idx].pinned == 0 && l.stats[notes_idx].dismisses == 2);
    spiral_learner_rank(&l, &cfg, &widgets, now);
    assert(l.stats[notes_idx].local_score < notes_before); /* dismiss penalty applied */

    char summary[2048];
    spiral_learner_format_summary(&l, &cfg, summary, sizeof(summary));
    assert(strstr(summary, "transitions:") != NULL);
    assert(strstr(summary, "terminal -> notes") != NULL);
    assert(strstr(summary, "active_app=") == NULL);
    assert(strstr(summary, "recent_searches:") == NULL);
    assert(strstr(summary, "dismiss=2") != NULL);

    assert(spiral_learner_save(&l, tmp));
    struct stat info;
    assert(stat(tmp, &info) == 0 && (info.st_mode & 0777) == 0600);
    assert(l.pending_event_count == 0 && l.pending_search_count == 0);

    struct spiral_learner l2;
    spiral_learner_init(&l2, &cfg);
    assert(spiral_learner_load(&l2, tmp));
    assert(l2.stats[weather_idx].clicks == 1);
    assert(l2.stats[weather_idx].total_dwell_sec >= 119.0);
    assert(l2.stats[notes_idx].dismisses == 2);
    assert(l2.transition_count >= 2);
    assert(l2.app_focus_count == 1 && strcmp(l2.app_focus[0].app_id, "foot") == 0);
    assert(strcmp(l2.app_focus[0].title, "nvim main.c") == 0);
    assert(l2.app_focus[0].dwell_sec >= 44.0);
    assert(l2.search_choice_count == 2);
    assert(spiral_learner_search_boost(&l2, "widget", "terminal") == 30);
    assert(l2.event_count >= 6);
    unlink(tmp); unlink(tmp_wal); unlink(tmp_shm);

    /* Legacy learner.json auto-imports transparently into spiral.db */
    char leg_json[] = "/tmp/spiral_test_legacy.json";
    char leg_db[] = "/tmp/spiral.db";
    char leg_wal[] = "/tmp/spiral.db-wal";
    char leg_shm[] = "/tmp/spiral.db-shm";
    unlink(leg_json); unlink(leg_db); unlink(leg_wal); unlink(leg_shm);
    FILE *lj = fopen(leg_json, "w"); assert(lj);
    fputs("{\"total_interactions\":7,\"last_insight\":\"migrated\","
          "\"widgets\":[{\"id\":\"clock\",\"clicks\":5,\"dwell\":30.0,\"dismisses\":1}]}\n", lj);
    fclose(lj);
    struct spiral_learner l3;
    spiral_learner_init(&l3, &cfg);
    assert(spiral_learner_load(&l3, leg_json));
    assert(l3.total_interactions == 7);
    assert(strcmp(l3.last_insight, "migrated") == 0);
    int clock_idx = -1;
    for (size_t i = 0; i < cfg.widget_count; i++) {
        if (strcmp(cfg.widgets[i].id, "clock") == 0) clock_idx = (int)i;
    }
    assert(clock_idx >= 0 && l3.stats[clock_idx].clicks == 5 && l3.stats[clock_idx].dismisses == 1);
    assert(access(leg_db, F_OK) == 0);
    unlink(leg_json); unlink(leg_db); unlink(leg_wal); unlink(leg_shm);

    /* Apply LLM scores */
    const char *ids[] = { "ai" };
    double scores[] = { 1.0 };
    const char *hints[] = { "Model ready" };
    spiral_learner_apply_llm(&l2, &cfg, ids, scores, hints, 1, "LLM ranked AI high");
    assert(strcmp(l2.last_insight, "LLM ranked AI high") == 0);

    printf("PASS: test_learner_ranking_and_persistence\n");
}

static void test_config_roundtrip_and_widgets(void) {
    char tmp[] = "/tmp/spiral_test_config.conf";
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    cfg.max_cells = 25;
    cfg.cell_size = 160;
    cfg.cell_gap = 24;
    cfg.cell_shrink = 0.06;
    cfg.show_numbers = true;
    cfg.vim_keys = true;
    cfg.weather_fetch = true;
    snprintf(cfg.weather_location, sizeof(cfg.weather_location), "Bengaluru");
    cfg.llm.provider = LLM_PROVIDER_OPENAI;
    snprintf(cfg.llm.endpoint, sizeof(cfg.llm.endpoint), "http://127.0.0.1:8080/v1/chat/completions");
    snprintf(cfg.llm.model, sizeof(cfg.llm.model), "test-model");
    snprintf(cfg.llm.api_key, sizeof(cfg.llm.api_key), "secret-token");
    cfg.llm.timeout_ms = 4000;
    cfg.llm.sync_interval_sec = 120;
    cfg.llm.blend_weight = 0.70;
    snprintf(cfg.theme.accent_hex, sizeof(cfg.theme.accent_hex), "#123456");
    snprintf(cfg.theme.ok_hex, sizeof(cfg.theme.ok_hex), "#00ff88");
    snprintf(cfg.theme.warn_hex, sizeof(cfg.theme.warn_hex), "#ff5500");
    snprintf(cfg.theme.wallpaper_path, sizeof(cfg.theme.wallpaper_path), "~/Pictures/wall.png");
    cfg.theme.cell_shape = CELL_SHAPE_HEXAGON;
    cfg.theme.opacity = 0.72;
    cfg.theme.blur = 20;

    char new_id[SPIRAL_STR_SMALL];
    assert(spiral_config_add_custom_widget(&cfg, new_id, sizeof(new_id)));
    assert(strcmp(new_id, "custom_1") == 0);
    assert(cfg.widget_count == 14);
    snprintf(cfg.widgets[13].title, sizeof(cfg.widgets[13].title), "Editor");
    snprintf(cfg.widgets[13].app_cmd, sizeof(cfg.widgets[13].app_cmd), "foot -e nvim");
    assert(!spiral_config_remove_widget(&cfg, 0)); /* Built-in cannot be removed */

    assert(spiral_config_save(&cfg, tmp));

    struct spiral_config cfg2;
    spiral_config_init_defaults(&cfg2);
    assert(spiral_config_load(&cfg2, tmp));
    assert(cfg2.max_cells == 25);
    assert(cfg2.cell_size == 160);
    assert(cfg2.cell_gap == 24);
    assert(cfg2.cell_shrink > 0.059 && cfg2.cell_shrink < 0.061);
    assert(cfg2.show_numbers == true);
    assert(cfg2.vim_keys == true);
    assert(cfg2.weather_fetch == true);
    assert(strcmp(cfg2.weather_location, "Bengaluru") == 0);
    assert(cfg2.llm.provider == LLM_PROVIDER_OPENAI);
    assert(strcmp(cfg2.llm.model, "test-model") == 0);
    assert(strcmp(cfg2.llm.api_key, "secret-token") == 0);
    assert(cfg2.llm.timeout_ms == 4000);
    assert(cfg2.llm.sync_interval_sec == 120);
    assert(cfg2.llm.blend_weight > 0.69 && cfg2.llm.blend_weight < 0.71);
    assert(strcmp(cfg2.theme.accent_hex, "#123456") == 0);
    assert(strcmp(cfg2.theme.ok_hex, "#00ff88") == 0);
    assert(strcmp(cfg2.theme.warn_hex, "#ff5500") == 0);
    assert(strcmp(cfg2.theme.wallpaper_path, "~/Pictures/wall.png") == 0);
    assert(cfg2.theme.cell_shape == CELL_SHAPE_HEXAGON);
    assert(cfg2.theme.opacity > 0.71 && cfg2.theme.opacity < 0.73);
    assert(cfg2.theme.blur == 20);
    assert(cfg2.widget_count == 14);
    assert(strcmp(cfg2.widgets[13].id, "custom_1") == 0);
    assert(strcmp(cfg2.widgets[13].title, "Editor") == 0);

    assert(spiral_config_remove_widget(&cfg2, 13));
    assert(cfg2.widget_count == 13);
    unlink(tmp);
    printf("PASS: test_config_roundtrip_and_widgets\n");
}

static void test_fixed_cell_size(void) {
    assert(spiral_normalize_cell_size(-10) == 0);
    assert(spiral_normalize_cell_size(0) == 0);
    assert(spiral_normalize_cell_size(20) == SPIRAL_CELL_SIZE_MIN);
    assert(spiral_normalize_cell_size(160) == 160);
    assert(spiral_normalize_cell_size(900) == SPIRAL_CELL_SIZE_MAX);

    assert(spiral_next_cell_size_preset(0, -1) == 0);
    assert(spiral_next_cell_size_preset(0, +1) == 96);
    assert(spiral_next_cell_size_preset(96, +1) == 128);
    assert(spiral_next_cell_size_preset(150, +1) == 160);
    assert(spiral_next_cell_size_preset(150, -1) == 128);
    assert(spiral_next_cell_size_preset(320, +1) == 320);

    struct spiral_layout l = {0};
    spiral_layout_ui(&l, 9, 1280, 800, 128, 0.0, -1);
    assert(l.cell_size == 128);
    assert(l.rects[0].w == 128 && l.rects[0].h == 128);
    assert(abs(l.output_w - l.rects[0].w - 2 * l.rects[0].x) <= 1);
    assert(abs(l.output_h - l.rects[0].h - 2 * l.rects[0].y) <= 1);
    assert_spiral_invariants(&l, l.gap);

    /* Oversized fixed cell size gracefully fits inside viewport */
    spiral_layout_ui(&l, 9, 1280, 800, 320, 0.0, -1);
    assert(l.bounds_w <= 1232 && l.bounds_h <= 720);
    assert(l.cell_size < 320 && l.cell_size > 0);
    assert(l.bounds_x >= 0 && l.bounds_y >= 0);
    assert_spiral_invariants(&l, l.gap);

    /* 25 cells with fixed 96px stays exact on 1280x800 */
    spiral_layout_ui(&l, 25, 1280, 800, 96, 0.0, -1);
    assert(l.cell_size == 96);
    assert(l.cell_count == 25);
    assert_spiral_invariants(&l, l.gap);

    /* Progressive per-rank spiral cell shrink */
    assert(spiral_normalize_cell_shrink(-0.5) == 0.0);
    assert(spiral_normalize_cell_shrink(0.04) > 0.039 && spiral_normalize_cell_shrink(0.04) < 0.041);
    assert(spiral_normalize_cell_shrink(0.9) == SPIRAL_CELL_SHRINK_MAX);
    spiral_layout_ui(&l, 9, 1280, 800, 0, 0.04, -1);
    assert(l.rects[0].w == l.cell_size && l.rects[0].h == l.cell_size);
    for (int i = 1; i < l.cell_count; i++) {
        assert(l.rects[i].w == l.rects[i].h);
        assert(l.rects[i].w < l.rects[i - 1].w);
    }
    assert_spiral_invariants(&l, l.gap);
    spiral_layout_ui(&l, 25, 1280, 800, 0, 0.04, -1);
    assert(l.rects[0].w == l.cell_size);
    assert(l.rects[24].w < l.rects[12].w && l.rects[12].w < l.rects[0].w);
    assert(l.rects[24].w > 50);
    assert_spiral_invariants(&l, l.gap);

    /* Configurable cell gap */
    assert(spiral_normalize_cell_gap(-5) == -1);
    assert(spiral_normalize_cell_gap(0) == 0);
    assert(spiral_normalize_cell_gap(24) == 24);
    assert(spiral_normalize_cell_gap(200) == SPIRAL_CELL_GAP_MAX);
    spiral_layout_ui(&l, 9, 1280, 800, 0, 0.0, 28);
    assert(l.gap == 28);
    assert(l.rects[1].x - (l.rects[0].x + l.rects[0].w) == 28);
    assert_spiral_invariants(&l, 28);
    spiral_layout_ui(&l, 9, 1280, 800, 0, 0.0, 0);
    assert(l.gap == 0);
    assert(l.rects[1].x == l.rects[0].x + l.rects[0].w);
    assert_spiral_invariants(&l, 0);

    /* Spiral step (Ctrl+n/p) and row edges (0/$) */
    assert(spiral_step_rank(0, 0, +1) == -1);
    assert(spiral_step_rank(9, 0, +1) == 1);
    assert(spiral_step_rank(9, 0, -1) == 8);
    assert(spiral_step_rank(9, 8, +1) == 0);
    spiral_layout_ui(&l, 9, 1280, 800, 0, 0.0, -1);
    /* Middle band of 9-cell spiral: left=rank5, center=rank0, right=rank1 */
    assert(spiral_row_edge_rank(&l, 9, 0, -1) == 5);
    assert(spiral_row_edge_rank(&l, 9, 0, +1) == 1);
    /* Top band of 9-cell spiral: left=rank4, top=rank3, right=rank2 */
    assert(spiral_row_edge_rank(&l, 9, 3, -1) == 4);
    assert(spiral_row_edge_rank(&l, 9, 3, +1) == 2);

    printf("PASS: test_fixed_cell_size\n");
}

static void test_settings_search_and_editing(void) {
    char tmp[] = "/tmp/spiral_test_settings.conf";
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    snprintf(cfg.config_path, sizeof(cfg.config_path), "%s", tmp);

    struct spiral_settings st;
    spiral_settings_init(&st, &cfg);
    assert(st.item_count > 50);

    /* Root view: hub, five categories and four actions */
    assert(st.view == SVIEW_ROOT);
    assert(st.cell_count == 10);
    assert(st.cells[0].kind == SCELL_HUB);
    spiral_settings_compute_layout(&st, &cfg, 1280, 800);
    assert(st.layout.cell_count == 10);

    /* Navigate into LLM & AI -> 9-cell spiral */
    spiral_settings_set_view(&st, &cfg, SVIEW_LLM, -1);
    assert(st.cell_count == 9);
    spiral_settings_compute_layout(&st, &cfg, 1280, 800);
    assert(st.layout.cell_count == 9);

    /* Default numbering is off (opt-in) */
    assert(cfg.show_numbers == false);

    /* Navigate into General -> 22-cell spiral containing max_cells, cell_size, cell_gap, cell_shrink, show_numbers, vim_keys & auto_add settings */
    spiral_settings_set_view(&st, &cfg, SVIEW_GENERAL, -1);
    assert(st.cell_count == 23);
    spiral_settings_compute_layout(&st, &cfg, 1280, 800);
    assert(st.layout.cell_count == 23);

    /* Vim motions are off by default (opt-in) and toggle from Settings */
    assert(cfg.vim_keys == false);
    spiral_settings_set_search(&st, &cfg, "vim_keys");
    assert(st.match_count == 1);
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(cfg.vim_keys == true);
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(cfg.vim_keys == false);
    spiral_settings_clear_search(&st, &cfg);

    /* Toggle show_numbers via search */
    spiral_settings_set_search(&st, &cfg, "show_numbers");
    assert(st.match_count == 1);
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(cfg.show_numbers == true);
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(cfg.show_numbers == false);
    spiral_settings_clear_search(&st, &cfg);

    /* Built-in widget detail -> 9-cell spiral */
    spiral_settings_set_view(&st, &cfg, SVIEW_WIDGET_DETAIL, 0);
    assert(st.cell_count == 9);
    /* Back returns to Widgets, then Root, then Close */
    assert(spiral_settings_back(&st, &cfg) == SETTINGS_CHG_NONE);
    assert(st.view == SVIEW_WIDGETS);
    assert(spiral_settings_back(&st, &cfg) == SETTINGS_CHG_NONE);
    assert(st.view == SVIEW_ROOT);
    assert(spiral_settings_back(&st, &cfg) == SETTINGS_CHG_CLOSE);

    /* Search hides mismatches globally across all views */
    spiral_settings_set_view(&st, &cfg, SVIEW_THEME, -1);
    spiral_settings_begin_search(&st);
    spiral_settings_search_append(&st, &cfg, "endpoint");
    assert(st.match_count == 3); /* endpoint, model, api_key descriptions */
    assert(st.cell_count == 4);  /* center hub + 3 matches only */
    assert(st.selected_rank == 1);
    spiral_settings_set_search(&st, &cfg, "endpoint url");
    assert(st.match_count == 1);
    assert(st.cell_count == 2);
    int idx = spiral_settings_item_at_rank(&st, 1);
    assert(idx >= 0 && strcmp(st.items[idx].key, "endpoint") == 0);

    /* Multi-token AND search hides mismatches */
    spiral_settings_set_search(&st, &cfg, "clock accent");
    assert(st.match_count == 1);
    assert(st.cell_count == 2);
    idx = spiral_settings_item_at_rank(&st, 1);
    assert(strcmp(st.items[idx].section, "Widget: Clock") == 0);
    assert(strcmp(st.items[idx].key, "accent") == 0);

    /* Non-matching search hides all outer tiles, keeping only center Search hub */
    spiral_settings_set_search(&st, &cfg, "zzzz_no_such_setting_xyz");
    assert(st.match_count == 0);
    assert(st.cell_count == 1);

    /* Clearing search restores Theme view (hub + 14 theme items + Back = 16) */
    spiral_settings_clear_search(&st, &cfg);
    assert(st.view == SVIEW_THEME);
    assert(st.cell_count == 16);

    /* Cycle cell_shape through all shapes */
    assert(spiral_cell_shape_from_str("hex") == CELL_SHAPE_HEXAGON);
    assert(spiral_cell_shape_from_str("oct") == CELL_SHAPE_OCTAGON);
    spiral_settings_set_search(&st, &cfg, "cell_shape");
    assert(st.match_count == 1);
    assert(cfg.theme.cell_shape == CELL_SHAPE_ROUNDED);
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(cfg.theme.cell_shape == CELL_SHAPE_SQUARE);
    spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert(cfg.theme.cell_shape == CELL_SHAPE_SQUIRCLE);

    /* Step opacity, blur, and cell_shrink */
    spiral_settings_set_search(&st, &cfg, "opacity");
    assert(st.match_count == 1);
    spiral_settings_step_rank(&st, &cfg, 1, -1);
    assert(cfg.theme.opacity > 0.76 && cfg.theme.opacity < 0.78);
    spiral_settings_set_search(&st, &cfg, "blur");
    assert(st.match_count == 1);
    spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert(cfg.theme.blur == 18);
    spiral_settings_set_search(&st, &cfg, "cell_shrink");
    assert(st.match_count == 1);
    spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert(cfg.cell_shrink > 0.049 && cfg.cell_shrink < 0.051);
    spiral_settings_set_search(&st, &cfg, "cell_gap");
    assert(st.match_count == 1);
    assert(cfg.cell_gap == -1);
    spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert(cfg.cell_gap == 0);
    spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert(cfg.cell_gap == 2);
    spiral_settings_activate_rank(&st, &cfg, 1);
    st.edit_buf[0] = '\0'; st.edit_len = 0;
    spiral_settings_edit_append(&st, "auto");
    spiral_settings_commit_edit(&st, &cfg);
    assert(cfg.cell_gap == -1);

    /* Step cell_size through fixed presets and auto-save */
    spiral_settings_set_search(&st, &cfg, "cell_size");
    assert(st.match_count == 1);
    unsigned chg = spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert((chg & SETTINGS_CHG_CONFIG) != 0);
    assert((chg & SETTINGS_CHG_SAVED) != 0);
    assert(cfg.cell_size == 96);
    spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert(cfg.cell_size == 128);
    spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert(cfg.cell_size == 160);
    spiral_settings_compute_layout(&st, &cfg, 1280, 800);
    assert(st.layout.cell_size == 160);

    /* Edit cell_size via center editor: "auto" -> 0, "180" -> 180 */
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(st.editing);
    st.edit_buf[0] = '\0'; st.edit_len = 0;
    spiral_settings_edit_append(&st, "auto");
    chg = spiral_settings_commit_edit(&st, &cfg);
    assert((chg & SETTINGS_CHG_CONFIG) != 0);
    assert(cfg.cell_size == 0);

    spiral_settings_activate_rank(&st, &cfg, 1);
    st.edit_buf[0] = '\0'; st.edit_len = 0;
    spiral_settings_edit_append(&st, "180");
    spiral_settings_commit_edit(&st, &cfg);
    assert(cfg.cell_size == 180);

    /* Step max_cells from 9 -> 25 */
    spiral_settings_set_search(&st, &cfg, "max_cells");
    assert(st.match_count == 1);
    chg = spiral_settings_step_rank(&st, &cfg, 1, +1);
    assert((chg & SETTINGS_CHG_CONFIG) != 0);
    assert(cfg.max_cells == 25);

    /* Validate and edit color */
    spiral_settings_set_search(&st, &cfg, "theme bg");
    assert(st.match_count == 1);
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(st.editing);
    st.edit_buf[0] = '\0'; st.edit_len = 0;
    spiral_settings_edit_append(&st, "not-a-color");
    chg = spiral_settings_commit_edit(&st, &cfg);
    assert(chg == SETTINGS_CHG_NONE);
    assert(st.status_is_error);
    assert(st.editing);

    st.edit_buf[0] = '\0'; st.edit_len = 0;
    spiral_settings_edit_append(&st, "223344");
    chg = spiral_settings_commit_edit(&st, &cfg);
    assert((chg & SETTINGS_CHG_CONFIG) != 0);
    assert(strcmp(cfg.theme.bg_hex, "#223344") == 0);

    /* Secret masking */
    spiral_settings_set_search(&st, &cfg, "api_key");
    assert(st.match_count == 1);
    idx = spiral_settings_item_at_rank(&st, 1);
    snprintf(cfg.llm.api_key, sizeof(cfg.llm.api_key), "sk-123456");
    char masked[64];
    spiral_settings_format_value(&st.items[idx], &cfg, true, masked, sizeof(masked));
    assert(strstr(masked, "sk-123456") == NULL);
    spiral_settings_begin_edit(&st, &cfg, idx);
    struct spiral_screen_spec screen;
    spiral_settings_build_screen(&st, &cfg, &screen);
    assert(screen.has_center_input && !strstr(screen.center_input.text, cfg.llm.api_key));
    spiral_settings_cancel_edit(&st);

    /* Learner sync preserves stats across custom widget add/remove */
    struct spiral_learner l;
    spiral_learner_init(&l, &cfg);
    spiral_learner_record_click(&l, 0, time(NULL));
    assert(spiral_config_add_custom_widget(&cfg, NULL, 0));
    spiral_learner_sync_widgets(&l, &cfg);
    assert(l.count == cfg.widget_count);
    assert(l.stats[0].clicks == 1);

    unlink(tmp);
    printf("PASS: test_settings_search_and_editing\n");
}

static void test_design_system_essential_apps(void) {
    char notes_path[] = "/tmp/spiral_test_notes.txt";
    char bm_path[] = "/tmp/spiral_test_bookmarks.txt";
    char weather_path[] = "/tmp/spiral_test_weather.txt";
    char cfg_path[] = "/tmp/spiral_test_apps.conf";
    char dir_path[] = "/tmp/spiral_test_files_dir";
    char sub_path[] = "/tmp/spiral_test_files_dir/alpha_dir";
    char file_a[] = "/tmp/spiral_test_files_dir/notes.md";
    char file_b[] = "/tmp/spiral_test_files_dir/todo.txt";
    unlink(notes_path);
    unlink(bm_path);
    unlink(weather_path);
    unlink(cfg_path);
    unlink(file_a);
    unlink(file_b);
    rmdir(sub_path);
    rmdir(dir_path);

    assert(mkdir(dir_path, 0755) == 0);
    assert(mkdir(sub_path, 0755) == 0);
    FILE *fa = fopen(file_a, "w"); assert(fa); fputs("hi\n", fa); fclose(fa);
    FILE *fb = fopen(file_b, "w"); assert(fb); fputs("todo\n", fb); fclose(fb);

    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    snprintf(cfg.notes_path, sizeof(cfg.notes_path), "%s", notes_path);
    snprintf(cfg.bookmarks_path, sizeof(cfg.bookmarks_path), "%s", bm_path);
    snprintf(cfg.weather_cache_path, sizeof(cfg.weather_cache_path), "%s", weather_path);
    snprintf(cfg.config_path, sizeof(cfg.config_path), "%s", cfg_path);

    struct spiral_widget_store store;
    spiral_widgets_init(&store);
    spiral_widgets_refresh(&store, &cfg, NULL, 0);

    struct spiral_app_state app = {0};
    struct spiral_screen_spec screen;

    /* 9-cell essential apps */
    spiral_apps_open(&app, SPIRAL_APP_CLOCK, &cfg, &store);
    assert(app.cell_count == 9);
    spiral_apps_activate_rank(&app, &cfg, &store, 2); /* Start stopwatch */
    assert(app.sw_running);
    spiral_apps_activate_rank(&app, &cfg, &store, 3); /* Reset stopwatch */
    assert(!app.sw_running && app.sw_elapsed == 0.0);
    spiral_apps_build_screen(&app, &screen);
    assert(screen.tile_count == 9);

    spiral_apps_open(&app, SPIRAL_APP_SYSTEM, &cfg, &store);
    assert(app.cell_count == 12);
    spiral_apps_open(&app, SPIRAL_APP_MEDIA, &cfg, &store);
    assert(app.cell_count == 9);
    struct spiral_app_result mres = spiral_apps_activate_rank(&app, &cfg, &store, 1);
    assert((mres.flags & APP_RES_EXEC) != 0 && strstr(mres.exec_cmd, "playerctl") != NULL);
    spiral_apps_open(&app, SPIRAL_APP_NETWORK, &cfg, &store);
    assert(app.cell_count == 9);
    spiral_apps_open(&app, SPIRAL_APP_WEATHER, &cfg, &store);
    assert(app.cell_count == 9);
    spiral_apps_activate_rank(&app, &cfg, &store, 2); /* Toggle auto-fetch */
    assert(cfg.weather_fetch == true);

    /* Notes: add, search hiding mismatches, toggle done, delete */
    spiral_apps_open(&app, SPIRAL_APP_NOTES, &cfg, &store);
    spiral_apps_activate_rank(&app, &cfg, &store, 1); /* Add Note */
    assert(app.input_mode == AINPUT_ADD_NOTE);
    spiral_apps_input_append(&app, &cfg, &store, "Ship design system");
    spiral_apps_commit_input(&app, &cfg, &store);
    spiral_apps_activate_rank(&app, &cfg, &store, 1);
    spiral_apps_input_append(&app, &cfg, &store, "Buy coffee");
    spiral_apps_commit_input(&app, &cfg, &store);
    assert(app.line_count == 2);

    spiral_apps_begin_search(&app);
    spiral_apps_input_append(&app, &cfg, &store, "coffee");
    assert(app.match_count == 1);
    assert(app.cell_count == 2); /* center hub + single match only */
    assert(app.selected_rank == 1);
    spiral_apps_clear_search(&app, &cfg, &store);
    assert(app.line_count == 2);

    spiral_apps_secondary_rank(&app, &cfg, &store, 2, false); /* Toggle done */
    assert(strncmp(app.lines[0], "[x] ", 4) == 0);
    spiral_apps_secondary_rank(&app, &cfg, &store, 2, true); /* Delete */
    assert(app.line_count == 1);

    /* Web / Bookmarks: add, open quoted URL, delete */
    spiral_apps_open(&app, SPIRAL_APP_WEB, &cfg, &store);
    spiral_apps_activate_rank(&app, &cfg, &store, 2); /* Add bookmark */
    spiral_apps_input_append(&app, &cfg, &store, "https://example.com");
    spiral_apps_commit_input(&app, &cfg, &store);
    assert(app.line_count == 1);
    struct spiral_app_result bres = spiral_apps_activate_rank(&app, &cfg, &store, 3);
    assert((bres.flags & APP_RES_EXEC) != 0 && (bres.flags & APP_RES_OPEN) && !strcmp(bres.exec_cmd, "https://example.com"));
    spiral_apps_secondary_rank(&app, &cfg, &store, 3, true);
    assert(app.line_count == 0);

    /* Files: sorted folders first, search hides mismatches, enter & back */
    spiral_apps_open(&app, SPIRAL_APP_FILES, &cfg, &store);
    snprintf(app.files_home, sizeof(app.files_home), "%s", dir_path);
    snprintf(app.files_cwd, sizeof(app.files_cwd), "%s", dir_path);
    spiral_apps_refresh(&app, &cfg, &store);
    assert(app.file_count == 3);
    assert(app.files[0].is_dir && strcmp(app.files[0].name, "alpha_dir") == 0);
    spiral_apps_begin_search(&app);
    spiral_apps_input_append(&app, &cfg, &store, "todo");
    assert(app.match_count == 1 && app.cell_count == 2);
    spiral_apps_clear_search(&app, &cfg, &store);
    spiral_apps_activate_rank(&app, &cfg, &store, 3); /* Enter alpha_dir */
    assert(strcmp(app.files_cwd, sub_path) == 0);
    struct spiral_app_result fres = spiral_apps_back(&app, &cfg, &store);
    assert((fres.flags & APP_RES_CLOSE) == 0 && strcmp(app.files_cwd, dir_path) == 0);
    fres = spiral_apps_back(&app, &cfg, &store);
    assert((fres.flags & APP_RES_CLOSE) != 0);

    /* Shell escaping */
    char q[64];
    spiral_shell_quote("a'b c", q, sizeof(q));
    assert(strcmp(q, "'a'\\''b c'") == 0);

    /* Media thumbnails & readable text preview in Files */
    char bin_file[] = "/tmp/spiral_test_files_dir/data.bin";
    char img_file[] = "/tmp/spiral_test_files_dir/photo.png";
    char vid_file[] = "/tmp/spiral_test_files_dir/clip.mp4";
    FILE *fbin = fopen(bin_file, "wb"); assert(fbin);
    const unsigned char nul_bytes[4] = { 0x89, 0x00, 0x01, 0x02 };
    fwrite(nul_bytes, 1, sizeof(nul_bytes), fbin); fclose(fbin);
    FILE *fimg = fopen(img_file, "w"); assert(fimg); fputs("png\n", fimg); fclose(fimg);
    FILE *fvid = fopen(vid_file, "w"); assert(fvid); fputs("mp4\n", fvid); fclose(fvid);
    assert(spiral_is_image_file("photo.png") && !spiral_is_image_file("todo.txt"));
    assert(spiral_is_video_file("clip.mp4") && !spiral_is_video_file("photo.png"));
    char prev[192];
    assert(spiral_read_text_preview(file_b, prev, sizeof(prev)) && strcmp(prev, "todo") == 0);
    assert(!spiral_read_text_preview(bin_file, prev, sizeof(prev)));

    spiral_apps_refresh(&app, &cfg, &store);
    bool got_img_thumb = false, got_vid_thumb = false, got_txt_prev = false, bin_clean = true;
    for (int r = 0; r < app.cell_count; r++) {
        if (strcmp(app.cells[r].spec.title, "photo.png") == 0) {
            got_img_thumb = (app.cells[r].spec.thumb_path[0] != '\0');
        } else if (strcmp(app.cells[r].spec.title, "clip.mp4") == 0) {
            got_vid_thumb = (app.cells[r].spec.thumb_path[0] != '\0');
        } else if (strcmp(app.cells[r].spec.title, "todo.txt") == 0) {
            got_txt_prev = (strcmp(app.cells[r].spec.preview_text, "todo") == 0);
        } else if (strcmp(app.cells[r].spec.title, "data.bin") == 0) {
            bin_clean = (app.cells[r].spec.preview_text[0] == '\0' && app.cells[r].spec.thumb_path[0] == '\0');
        }
    }
    assert(got_img_thumb && got_vid_thumb && got_txt_prev && bin_clean);
    unlink(bin_file); unlink(img_file); unlink(vid_file);

    /* Wallpaper picker hides non-images, picks image & clears cleanly */
    char wall_img[] = "/tmp/spiral_test_files_dir/hero.png";
    FILE *fi = fopen(wall_img, "w"); assert(fi); fputs("png\n", fi); fclose(fi);
    struct spiral_settings wst;
    spiral_settings_init(&wst, &cfg);
    spiral_settings_set_search(&wst, &cfg, "pick image");
    assert(wst.match_count == 1);
    assert((spiral_settings_activate_rank(&wst, &cfg, 1) & SETTINGS_CHG_PICK_WALLPAPER) != 0);

    spiral_apps_open_wallpaper_picker(&app, &cfg, &store);
    snprintf(app.files_home, sizeof(app.files_home), "%s", dir_path);
    snprintf(app.files_cwd, sizeof(app.files_cwd), "%s", dir_path);
    spiral_apps_refresh(&app, &cfg, &store);
    assert(app.files_pick_wallpaper);
    int img_rank = -1;
    bool saw_txt = false;
    for (int r = 0; r < app.cell_count; r++) {
        if (strcmp(app.cells[r].spec.title, "todo.txt") == 0) saw_txt = true;
        if (strcmp(app.cells[r].spec.title, "hero.png") == 0) img_rank = r;
    }
    assert(!saw_txt && img_rank > 0);
    struct spiral_app_result wres = spiral_apps_activate_rank(&app, &cfg, &store, img_rank);
    assert((wres.flags & APP_RES_CONFIG_CHANGED) != 0 && (wres.flags & APP_RES_CLOSE) != 0);
    assert(strcmp(cfg.theme.wallpaper_path, wall_img) == 0);

    /* Clear tile appears when wallpaper is set */
    spiral_apps_open_wallpaper_picker(&app, &cfg, &store);
    int clear_rank = -1;
    for (int r = 0; r < app.cell_count; r++) {
        if (strcmp(app.cells[r].spec.title, "Clear") == 0) clear_rank = r;
    }
    assert(clear_rank > 0);
    wres = spiral_apps_activate_rank(&app, &cfg, &store, clear_rank);
    assert((wres.flags & APP_RES_CONFIG_CHANGED) != 0 && (wres.flags & APP_RES_CLOSE) != 0);
    assert(cfg.theme.wallpaper_path[0] == '\0');
    unlink(wall_img);

    /* Apps launcher lookup + icon resolution */
    assert(spiral_app_kind_from_name("apps") == SPIRAL_APP_LAUNCHER);
    assert(spiral_app_kind_from_name("bookmarks") == SPIRAL_APP_WEB);
    char test_ico[] = "/tmp/spiral_test_app_icon.png";
    FILE *fico = fopen(test_ico, "w"); assert(fico); fputs("png\n", fico); fclose(fico);
    char resolved[SPIRAL_STR_LONG];
    assert(spiral_resolve_app_icon(test_ico, resolved, sizeof(resolved)));
    assert(strcmp(resolved, test_ico) == 0);
    assert(!spiral_resolve_app_icon("/tmp/spiral_no_such_icon_xyz.png", resolved, sizeof(resolved)));
    unlink(test_ico);
    spiral_apps_open(&app, SPIRAL_APP_LAUNCHER, &cfg, &store);
    assert(app.cell_count >= 2); /* Hub + Home (+ installed apps) */

    unlink(notes_path);
    unlink(bm_path);
    unlink(weather_path);
    unlink(cfg_path);
    unlink(file_a);
    unlink(file_b);
    rmdir(sub_path);
    rmdir(dir_path);
    printf("PASS: test_design_system_essential_apps\n");
}

static void test_universal_search(void) {
    char notes_path[] = "/tmp/spiral_test_usearch_notes.txt";
    char bm_path[] = "/tmp/spiral_test_usearch_bm.txt";
    FILE *fn = fopen(notes_path, "w"); assert(fn);
    fputs("[ ] Ship spiral universal search\n[x] Drink tea\n", fn); fclose(fn);
    FILE *fb = fopen(bm_path, "w"); assert(fb);
    fputs("https://spiral.example/docs\n", fb); fclose(fb);

    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    snprintf(cfg.notes_path, sizeof(cfg.notes_path), "%s", notes_path);
    snprintf(cfg.bookmarks_path, sizeof(cfg.bookmarks_path), "%s", bm_path);

    struct spiral_settings st;
    spiral_settings_init(&st, &cfg);

    struct spiral_universal_search us;
    spiral_search_init(&us);
    spiral_search_open(&us, &cfg, &st);
    assert(us.active && us.typing);
    assert(us.cell_count == 9); /* center Search hub + top 8 widgets */
    assert(us.cells[0].kind == USEARCH_HUB);
    assert(us.selected_rank == 1); /* highlight jumps to top match */

    /* Multi-token match finds settings, notes, bookmarks, and hides mismatches */
    spiral_search_set_query(&us, &cfg, &st, "theme blur");
    assert(us.total_matches == 1);
    assert(us.cell_count == 2);
    assert(us.selected_rank == 1);
    assert(us.cells[1].kind == USEARCH_SETTING);
    assert(strcmp(us.cells[1].target, "blur") == 0);

    spiral_search_set_query(&us, &cfg, &st, "universal search");
    assert(us.total_matches >= 1);
    bool found_note = false;
    for (int i = 1; i < us.cell_count; i++) {
        if (us.cells[i].kind == USEARCH_NOTE) found_note = true;
    }
    assert(found_note);

    spiral_search_set_query(&us, &cfg, &st, "spiral.example");
    assert(us.total_matches == 1);
    assert(us.cells[1].kind == USEARCH_BOOKMARK);

    /* Zero-match search hides all outer tiles completely */
    spiral_search_set_query(&us, &cfg, &st, "zzzz_no_such_universal_item_xyz");
    assert(us.total_matches == 0);
    assert(us.cell_count == 1);
    assert(us.selected_rank == 0);

    /* Screen spec enables wrapped center input while typing */
    struct spiral_screen_spec screen;
    spiral_search_build_screen(&us, &screen);
    assert(screen.has_center_input);
    assert(screen.selected_rank == 0);
    assert(screen.tile_count == 1);
    assert(strcmp(screen.center_input.heading, "Search") == 0);

    spiral_search_close(&us);
    assert(!us.active && us.cell_count == 0);
    unlink(notes_path);
    unlink(bm_path);
    printf("PASS: test_universal_search\n");
}

static void test_auto_add_apps(void) {
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    assert(cfg.auto_add_apps == true);
    assert(cfg.auto_add_min_uses == 3);
    cfg.auto_add_min_uses = 3;

    struct spiral_learner l;
    spiral_learner_init(&l, &cfg);
    struct spiral_widget_store store;
    spiral_widgets_init(&store);

    struct spiral_desktop_entry desktops[4];
    memset(desktops, 0, sizeof(desktops));

    snprintf(desktops[0].desktop_id, sizeof(desktops[0].desktop_id), "spotify");
    snprintf(desktops[0].wm_class, sizeof(desktops[0].wm_class), "Spotify");
    snprintf(desktops[0].name, sizeof(desktops[0].name), "Spotify");
    snprintf(desktops[0].icon, sizeof(desktops[0].icon), "spotify");
    snprintf(desktops[0].exec, sizeof(desktops[0].exec), "spotify");

    snprintf(desktops[1].desktop_id, sizeof(desktops[1].desktop_id), "org.gnome.Nautilus");
    snprintf(desktops[1].name, sizeof(desktops[1].name), "Files");
    snprintf(desktops[1].icon, sizeof(desktops[1].icon), "org.gnome.Nautilus");
    snprintf(desktops[1].exec, sizeof(desktops[1].exec), "nautilus");

    snprintf(desktops[2].desktop_id, sizeof(desktops[2].desktop_id), "discord");
    snprintf(desktops[2].wm_class, sizeof(desktops[2].wm_class), "discord");
    snprintf(desktops[2].name, sizeof(desktops[2].name), "Discord");
    snprintf(desktops[2].icon, sizeof(desktops[2].icon), "discord");
    snprintf(desktops[2].exec, sizeof(desktops[2].exec), "discord");

    snprintf(desktops[3].desktop_id, sizeof(desktops[3].desktop_id), "code");
    snprintf(desktops[3].wm_class, sizeof(desktops[3].wm_class), "Code");
    snprintf(desktops[3].name, sizeof(desktops[3].name), "VS Code");
    snprintf(desktops[3].icon, sizeof(desktops[3].icon), "vscode");
    snprintf(desktops[3].exec, sizeof(desktops[3].exec), "code");

    time_t now = 1766200000;
    /* Built-in duplicate ("Files") must never be auto-added */
    spiral_learner_record_search_select(&l, "files", "app", "nautilus", "Files", -1, now);
    spiral_learner_record_search_select(&l, "files", "app", "nautilus", "Files", -1, now + 1);
    spiral_learner_record_search_select(&l, "files", "app", "nautilus", "Files", -1, now + 2);

    /* Below threshold: Discord opened only twice */
    spiral_learner_record_search_select(&l, "disc", "app", "discord", "Discord", -1, now);
    spiral_learner_record_search_select(&l, "disc", "app", "discord", "Discord", -1, now + 1);

    /* Qualifies by opens/switches: Spotify (2 launches + 1 focus switch = 3) */
    spiral_learner_record_search_select(&l, "spot", "app", "spotify", "Spotify", -1, now);
    spiral_learner_record_search_select(&l, "spot", "app", "spotify", "Spotify", -1, now + 5);
    spiral_learner_record_focus(&l, -1, "Spotify", "Spotify", now + 10);

    /* Qualifies by dwell alone: VS Code (1 switch, 240s >= 3*60s) */
    spiral_learner_record_focus(&l, -1, "Code", "main.c - VS Code", now + 20);
    spiral_learner_record_app_dwell(&l, -1, "Code", "main.c - VS Code", 240.0, now + 260);

    int added = spiral_learner_auto_add_apps(&l, &cfg, desktops, 4, now + 300);
    assert(added == 2);
    assert(cfg.widget_count == 15);
    assert(l.count == 15);

    int spotify_idx = -1, code_idx = -1;
    for (size_t i = 0; i < cfg.widget_count; i++) {
        assert(strcmp(cfg.widgets[i].id, "auto_org_gnome_nautilus") != 0);
        assert(strcmp(cfg.widgets[i].id, "auto_discord") != 0);
        if (strcmp(cfg.widgets[i].id, "auto_spotify") == 0) spotify_idx = (int)i;
        if (strcmp(cfg.widgets[i].id, "auto_code") == 0) code_idx = (int)i;
    }
    assert(spotify_idx >= 0 && code_idx >= 0);
    assert(cfg.widgets[spotify_idx].auto_added == true);
    assert(strcmp(cfg.widgets[spotify_idx].title, "Spotify") == 0);
    assert(strcmp(cfg.widgets[spotify_idx].icon_name, "spotify") == 0);
    assert(strcmp(cfg.widgets[spotify_idx].app_cmd, "spotify") == 0);
    assert(strcmp(cfg.widgets[spotify_idx].app_id, "Spotify") == 0);
    assert(l.stats[spotify_idx].clicks == 3);
    assert(l.stats[code_idx].total_dwell_sec >= 240.0);

    /* Re-running is idempotent */
    assert(spiral_learner_auto_add_apps(&l, &cfg, desktops, 4, now + 310) == 0);

    /* Config roundtrip preserves auto_add settings, icon_name, and auto_added flag */
    const char *cfg_path = "/tmp/spiral_test_autoadd.conf";
    const char *db_path = "/tmp/spiral_test_autoadd.db";
    unlink(cfg_path);
    unlink(db_path);
    cfg.auto_add_min_uses = 2;
    assert(spiral_config_save(&cfg, cfg_path));

    struct spiral_config cfg2;
    spiral_config_init_defaults(&cfg2);
    assert(spiral_config_load(&cfg2, cfg_path));
    assert(cfg2.auto_add_apps == true);
    assert(cfg2.auto_add_min_uses == 2);
    assert(cfg2.widget_count == 15);
    assert(cfg2.widgets[spotify_idx].auto_added == true);
    assert(strcmp(cfg2.widgets[spotify_idx].icon_name, "spotify") == 0);

    /* Removing an auto-added widget and ignoring it persists in SQLite3 */
    assert(spiral_config_remove_widget(&cfg2, (size_t)spotify_idx));
    spiral_learner_ignore_auto(&l, "auto_spotify");
    spiral_learner_sync_widgets(&l, &cfg2);
    assert(spiral_learner_save(&l, db_path));

    struct spiral_learner l2;
    spiral_learner_init(&l2, &cfg2);
    assert(spiral_learner_load(&l2, db_path));
    assert(spiral_learner_is_auto_ignored(&l2, "auto_spotify"));

    /* Ignored Spotify stays out; Discord now qualifies at min_uses = 2 */
    int added2 = spiral_learner_auto_add_apps(&l2, &cfg2, desktops, 4, now + 400);
    assert(added2 == 1);
    bool found_discord = false, found_spotify = false;
    for (size_t i = 0; i < cfg2.widget_count; i++) {
        if (strcmp(cfg2.widgets[i].id, "auto_discord") == 0) found_discord = true;
        if (strcmp(cfg2.widgets[i].id, "auto_spotify") == 0) found_spotify = true;
    }
    assert(found_discord && !found_spotify);

    /* Ranking works cleanly with auto-added apps */
    spiral_learner_rank(&l2, &cfg2, &store, now + 410);
    assert(l2.ranked_count == 15);

    unlink(cfg_path);
    unlink(db_path);
    unlink("/tmp/spiral_test_autoadd.db-wal");
    unlink("/tmp/spiral_test_autoadd.db-shm");
    printf("PASS: test_auto_add_apps\n");
}

static void test_cli_providers(void) {
    struct spiral_config cfg, loaded;
    spiral_config_init_defaults(&cfg);
    spiral_config_init_defaults(&loaded);
    char path[] = "/tmp/spiral_test_cli.XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    close(fd);
    snprintf(cfg.config_path, sizeof(cfg.config_path), "%s", path);

    struct spiral_settings settings;
    spiral_settings_init(&settings, &cfg);
    spiral_settings_set_view(&settings, &cfg, SVIEW_LLM, -1);
    assert(settings.cell_count == 9);
    int provider_rank = 1;
    int item = spiral_settings_item_at_rank(&settings, provider_rank);
    assert(item >= 0 && settings.items[item].field == SET_LLM_PROVIDER);
    assert(spiral_settings_step_rank(&settings, &cfg, provider_rank, -1) & SETTINGS_CHG_LLM);
    assert(cfg.llm.provider == LLM_PROVIDER_CLAUDE);
    assert(settings.cell_count == 7);
    int model_rank = 2;
    item = spiral_settings_item_at_rank(&settings, model_rank);
    assert(item >= 0 && settings.items[item].field == SET_LLM_MODEL);
    assert(strcmp(settings.cells[model_rank].subline, "haiku (default)") == 0);
    spiral_settings_activate_rank(&settings, &cfg, model_rank);
    assert(settings.editing && settings.edit_buf[0] == '\0');
    spiral_settings_edit_append(&settings, "sonnet");
    assert(spiral_settings_commit_edit(&settings, &cfg) & SETTINGS_CHG_LLM);
    assert(spiral_config_load(&loaded, path));
    assert(loaded.llm.provider == LLM_PROVIDER_CLAUDE);
    assert(strcmp(loaded.llm.claude_model, "sonnet") == 0);

    assert(spiral_settings_step_rank(&settings, &cfg, provider_rank, -1) & SETTINGS_CHG_LLM);
    assert(cfg.llm.provider == LLM_PROVIDER_PI);
    assert(settings.cell_count == 7);
    item = spiral_settings_item_at_rank(&settings, model_rank);
    assert(item >= 0 && settings.items[item].field == SET_LLM_MODEL);
    assert(strcmp(settings.cells[model_rank].subline, "Pi default") == 0);
    spiral_settings_activate_rank(&settings, &cfg, model_rank);
    assert(settings.editing && settings.edit_buf[0] == '\0');
    spiral_settings_edit_append(&settings, "ollama/qwen2.5:0.5b");
    assert(spiral_settings_commit_edit(&settings, &cfg) & SETTINGS_CHG_LLM);
    assert(spiral_config_load(&loaded, path));
    assert(loaded.llm.provider == LLM_PROVIDER_PI);
    assert(strcmp(loaded.llm.pi_model, "ollama/qwen2.5:0.5b") == 0);

    assert(spiral_settings_step_rank(&settings, &cfg, provider_rank, -1) & SETTINGS_CHG_LLM);
    assert(cfg.llm.provider == LLM_PROVIDER_CODEX);
    assert(settings.cell_count == 7);
    item = spiral_settings_item_at_rank(&settings, model_rank);
    assert(item >= 0 && settings.items[item].field == SET_LLM_MODEL);
    assert(strcmp(settings.cells[model_rank].subline, "Codex default") == 0);
    spiral_settings_activate_rank(&settings, &cfg, model_rank);
    assert(settings.editing && settings.edit_buf[0] == '\0');
    spiral_settings_edit_append(&settings, "gpt-6-luna");
    assert(spiral_settings_commit_edit(&settings, &cfg) & SETTINGS_CHG_LLM);
    assert(strcmp(cfg.llm.model, "qwen2.5:0.5b") == 0);
    assert(spiral_config_load(&loaded, path));
    assert(loaded.llm.provider == LLM_PROVIDER_CODEX);
    assert(strcmp(loaded.llm.codex_model, "gpt-6-luna") == 0);
    assert(strcmp(loaded.llm.pi_model, "ollama/qwen2.5:0.5b") == 0);
    assert(strcmp(loaded.llm.claude_model, "sonnet") == 0);
    assert(loaded.llm.sync_interval_sec == 0);
    assert(spiral_settings_step_rank(&settings, &cfg, provider_rank, 1) & SETTINGS_CHG_LLM);
    assert(spiral_settings_step_rank(&settings, &cfg, provider_rank, 1) & SETTINGS_CHG_LLM);
    assert(spiral_settings_step_rank(&settings, &cfg, provider_rank, 1) & SETTINGS_CHG_LLM);
    assert(cfg.llm.provider == LLM_PROVIDER_NONE);
    assert(settings.cell_count == 9);
    unlink(path);
}

static void test_security_boundaries(void) {
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    assert(cfg.llm.provider == LLM_PROVIDER_NONE && cfg.llm.sync_interval_sec == 0);
    assert(spiral_llm_endpoint_allowed(cfg.llm.endpoint));
    assert(spiral_llm_endpoint_allowed("http://[::1]:1234/api"));
    assert(spiral_llm_endpoint_allowed("http://localhost:8080"));
    assert(spiral_llm_endpoint_allowed("https://example.org/api"));
    assert(!spiral_llm_endpoint_allowed("http://example.org"));
    assert(!spiral_llm_endpoint_allowed("http://localhost.example.org"));
    assert(!spiral_llm_endpoint_allowed("http://127.0.0.1@example.org"));
    assert(!spiral_llm_endpoint_allowed("file:///tmp/model"));
    assert(!spiral_llm_endpoint_allowed("ftp://localhost"));
    assert(!spiral_llm_endpoint_allowed(""));

    struct spiral_learner learner;
    spiral_learner_init(&learner, &cfg);
    spiral_learner_record_focus(&learner, 0, "private-app", "private-title", 1);
    spiral_learner_record_search_select(&learner, "private-query", "note",
                                        "private-note", "private-note", -1, 2);
    spiral_learner_apply_prompt(&learner, &cfg, "private-prompt", 3);
    char buf[2048];
    spiral_learner_format_summary(&learner, &cfg, buf, sizeof(buf));
    assert(!strstr(buf, "private-"));
    struct spiral_widget_store widgets = {.sys = {.net_up = true, .net_name = "private-net",
        .net_ip = "private-ip", .media_title = "private-media", .weather_summary = "private-weather"}};
    spiral_widgets_format_context(&widgets, buf, sizeof(buf));
    assert(!strstr(buf, "private-"));

    char cmd[] = "app \"two words\" '$HOME' a\\ b ; *";
    char *argv[8];
    assert(spiral_parse_argv(cmd, argv, 8));
    assert(!strcmp(argv[1], "two words") && !strcmp(argv[2], "$HOME"));
    assert(!strcmp(argv[3], "a b") && !strcmp(argv[4], ";") && !strcmp(argv[5], "*") && !argv[6]);
    char broken[] = "app 'unfinished";
    char long_cmd[] = "app a b";
    assert(!spiral_parse_argv(broken, argv, 8));
    assert(!spiral_parse_argv(long_cmd, argv, 3));

    char dir[] = "/tmp/spiral-private-XXXXXX";
    assert(mkdtemp(dir));
    char path[128], old_tmp[128], subdir[128];
    snprintf(path, sizeof(path), "%s/config/spiral.conf", dir);
    snprintf(subdir, sizeof(subdir), "%s/config", dir);
    snprintf(old_tmp, sizeof(old_tmp), "%s/config/spiral.conf.tmp", dir);
    strcpy(cfg.llm.api_key, "test-key");
    mode_t old = umask(0);
    assert(spiral_config_save(&cfg, path));
    struct stat st;
    assert(!stat(subdir, &st) && (st.st_mode & 0777) == 0700);
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0600);
    assert(!chmod(path, 0644));
    assert(spiral_config_load(&cfg, path));
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0600);
    assert(!symlink("untouched", old_tmp));
    assert(spiral_config_save(&cfg, path));
    umask(old);
    assert(!lstat(old_tmp, &st) && S_ISLNK(st.st_mode));
    assert(!unlink(old_tmp) && !unlink(path) && !rmdir(subdir) && !rmdir(dir));
    puts("PASS: test_security_boundaries");
}

static void test_notifications(void) {
    static struct spiral_notify_store s;
    memset(&s, 0, sizeof(s));
    uint32_t a = spiral_notify_add(&s, 0, "Mail", "First", "body", false, true, 100);
    uint32_t b = spiral_notify_add(&s, 0, "Chat", "Second", "", true, false, 101);
    assert(a && b && a != b && s.count == 2 && s.items[0].id == b);

    /* Replacing keeps the id and position. */
    assert(spiral_notify_add(&s, a, "Mail", "Updated", "", false, true, 102) == a);
    assert(s.count == 2 && strcmp(s.items[1].summary, "Updated") == 0);

    /* Activating a default action reports it, then the dismissal. */
    spiral_notify_activate(&s, a);
    assert(s.count == 1 && s.event_count == 2);
    assert(s.events[0].id == a && s.events[0].reason == 0);
    assert(s.events[1].reason == NOTIFY_DISMISSED);
    assert(!spiral_notify_close(&s, a, NOTIFY_DISMISSED));

    /* The store is bounded; the oldest entry expires. */
    s.event_count = 0;
    for (int i = 0; i < SPIRAL_NOTIFY_MAX + 3; i++)
        spiral_notify_add(&s, 0, "Spam", "x", "", false, false, 200 + i);
    assert(s.count == SPIRAL_NOTIFY_MAX && !spiral_notify_find(&s, b));
    assert(s.events[0].reason == NOTIFY_EXPIRED);
    spiral_notify_clear(&s);
    assert(s.count == 0);

    /* Truncation never splits a UTF-8 sequence. */
    char small[4];
    spiral_notify_copy(small, sizeof(small), "ab\xc3\xa9");
    assert(strcmp(small, "ab") == 0);

    /* The Notifications app lists, searches and dismisses entries. */
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    struct spiral_widget_store store;
    spiral_widgets_init(&store);
    store.notifications = &s;
    spiral_notify_add(&s, 0, "Mail", "Invoice", "due today", false, false, 300);
    static struct spiral_app_state app;
    memset(&app, 0, sizeof(app));
    spiral_apps_open(&app, SPIRAL_APP_NOTIFICATIONS, &cfg, &store);
    assert(app.cell_count == 5); /* hub, quiet, clear, entry, home */
    assert(app.cells[3].kind == ACELL_NOTIFICATION);
    struct spiral_app_result r = spiral_apps_activate_rank(&app, &cfg, &store, 1);
    assert((r.flags & APP_RES_NOTIFY) && s.do_not_disturb);
    spiral_apps_begin_search(&app);
    spiral_apps_input_append(&app, &cfg, &store, "due");
    assert(app.match_count == 1 && app.cell_count == 2);
    r = spiral_apps_secondary_rank(&app, &cfg, &store, 1, true);
    assert((r.flags & APP_RES_NOTIFY) && s.count == 0);

    printf("PASS: test_notifications\n");
}

static void test_notification_actions(void) {
    static struct spiral_notify_store s;
    memset(&s, 0, sizeof(s));
    uint32_t id = spiral_notify_add(&s, 0, "Mail", "Invite", "Lunch?", false, true, 100);
    struct spiral_notification *n = spiral_notify_find(&s, id);
    char long_key[SPIRAL_NOTIFY_KEY + 1];
    memset(long_key, 'k', sizeof(long_key) - 1);
    long_key[sizeof(long_key) - 1] = '\0';
    /* A truncated key would invoke nothing, so it is refused; labels truncate. */
    assert(!spiral_notify_add_action(n, long_key, "x"));
    assert(!spiral_notify_add_action(n, "", "x") && !spiral_notify_add_action(n, "default", "x"));
    char label[80];
    memset(label, 'a', 46);
    strcpy(label + 46, "\xc3\xa9tail");
    assert(spiral_notify_add_action(n, "yes", label));
    assert(strlen(n->actions[0].label) == 46);
    assert(!spiral_notify_add_action(n, "yes", "again"));
    assert(spiral_notify_add_action(n, "no", "No"));
    assert(spiral_notify_add_action(n, "later", ""));
    assert(spiral_notify_add_action(n, "more", "More"));
    assert(!spiral_notify_add_action(n, "fifth", "Fifth") && n->action_count == 4);
    assert(strcmp(n->actions[2].label, "later") == 0);

    /* Unknown keys do nothing; known ones report, then close. */
    assert(!spiral_notify_invoke(&s, id, "bogus") && s.event_count == 0);
    n->resident = true;
    assert(spiral_notify_invoke(&s, id, n->actions[1].key));
    assert(s.count == 1 && s.event_count == 1 && strcmp(s.events[0].key, "no") == 0);
    assert(spiral_notify_find(&s, id)->read);
    n = spiral_notify_find(&s, id);
    n->resident = false;
    assert(spiral_notify_invoke(&s, id, n->actions[0].key));
    assert(s.count == 0 && s.event_count == 3 && strcmp(s.events[1].key, "yes") == 0);
    assert(s.events[2].reason == NOTIFY_DISMISSED);

    /* A sender that left can no longer receive anything. */
    id = spiral_notify_add(&s, 0, "Mail", "Invite", "", false, true, 101);
    n = spiral_notify_find(&s, id);
    spiral_notify_add_action(n, "yes", "Yes");
    strcpy(n->sender, ":1.7");
    assert(!spiral_notify_sender_gone(&s, ":1.8"));
    assert(spiral_notify_sender_gone(&s, ":1.7"));
    assert(n->action_count == 0 && !n->has_default_action);
    assert(!spiral_notify_invoke(&s, id, "yes"));

    /* Opening an entry shows it with a tile per action. */
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    struct spiral_widget_store store;
    spiral_widgets_init(&store);
    store.notifications = &s;
    spiral_notify_clear(&s);
    s.event_count = 0;
    id = spiral_notify_add(&s, 0, "Mail", "Invite", "Lunch?", false, true, 102);
    spiral_notify_add_action(spiral_notify_find(&s, id), "yes", "Accept");
    static struct spiral_app_state app;
    memset(&app, 0, sizeof(app));
    spiral_apps_open(&app, SPIRAL_APP_NOTIFICATIONS, &cfg, &store);
    spiral_apps_activate_rank(&app, &cfg, &store, 3);
    assert(app.notify_detail == id && app.cell_count == 5); /* hub, open, accept, dismiss, back */
    assert(app.selected_rank == 1 && spiral_notify_find(&s, id)->read && s.event_count == 0);
    struct spiral_screen_spec *screen = calloc(1, sizeof(*screen));
    spiral_apps_build_screen(&app, screen);
    assert(screen->has_center_input && screen->center_input.read_only);
    assert(strcmp(screen->center_input.text, "Lunch?") == 0);
    free(screen);
    struct spiral_app_result r = spiral_apps_back(&app, &cfg, &store);
    assert(!(r.flags & APP_RES_CLOSE) && !app.notify_detail && app.selected_rank == 3);
    spiral_apps_activate_rank(&app, &cfg, &store, 3);
    r = spiral_apps_activate_rank(&app, &cfg, &store, 2);
    assert((r.flags & APP_RES_NOTIFY) && s.count == 0 && !app.notify_detail);
    assert(s.event_count == 2 && strcmp(s.events[0].key, "yes") == 0);
    puts("PASS: test_notification_actions");
}

static void test_notification_history(void) {
    char dir[] = "/tmp/spiral_notify_XXXXXX";
    assert(mkdtemp(dir));
    char path[128];
    snprintf(path, sizeof(path), "%s/spiral.db", dir);

    /* A database from before history was saved gains the table on open. */
    sqlite3 *db = NULL;
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    assert(sqlite3_exec(db, "CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
                            "INSERT INTO meta VALUES ('total_interactions','7');",
                        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    assert(!chmod(path, 0644));

    static struct spiral_notify_store s, loaded;
    memset(&s, 0, sizeof(s));
    assert(spiral_db_load_notifications(&s, path) && s.count == 0 && s.last_id == 0);
    struct stat st;
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0600);

    char body[400];
    memset(body, 'b', 190);
    strcpy(body + 190, "\xc3\xa9 cut off");
    uint32_t a = spiral_notify_add(&s, 0, "Mail", "Invoice", body, true, true, 1000);
    spiral_notify_add_action(spiral_notify_find(&s, a), "pay", "Pay");
    spiral_notify_mark_read(&s, a);
    uint32_t t = spiral_notify_add(&s, 0, "Player", "Song", "", false, false, 1001);
    spiral_notify_find(&s, t)->transient = true;
    uint32_t c = spiral_notify_add(&s, 0, "Chat", "Hi", "there", false, false, 1002);
    assert(spiral_db_save_notifications(&s, path, true) && !s.dirty);

    memset(&loaded, 0, sizeof(loaded));
    assert(spiral_db_load_notifications(&loaded, path));
    assert(loaded.count == 2 && loaded.items[0].id == c && loaded.items[1].id == a);
    assert(!spiral_notify_find(&loaded, t) && loaded.last_id == c && loaded.event_count == 0);
    struct spiral_notification *n = spiral_notify_find(&loaded, a);
    assert(n->restored && n->read && n->critical && n->when == 1000);
    assert(!n->action_count && !n->has_default_action && strlen(n->body) == 190);
    assert(!strcmp(n->app, "Mail") && !strcmp(n->summary, "Invoice"));

    /* Restored entries signal nobody, and new ids do not reuse theirs. */
    spiral_notify_activate(&loaded, c);
    assert(loaded.count == 1 && loaded.event_count == 0 && loaded.dirty);
    uint32_t d = spiral_notify_add(&loaded, a, "Other", "Stale id", "", false, false, 1003);
    assert(d != a && d > c && loaded.count == 2);
    assert(spiral_notify_add(&loaded, a, "Mail", "Replaced", "", false, false, 1004) == a);
    assert(!spiral_notify_find(&loaded, a)->restored);

    /* Dismissals reach the disk, and ids survive an emptied history. */
    spiral_notify_clear(&loaded);
    assert(spiral_db_save_notifications(&loaded, path, true));
    memset(&s, 0, sizeof(s));
    assert(spiral_db_load_notifications(&s, path) && s.count == 0 && s.last_id == d);

    for (int i = 0; i < SPIRAL_NOTIFY_MAX + 5; i++)
        spiral_notify_add(&s, 0, "Spam", "x", "", false, false, 2000 + i);
    assert(spiral_db_save_notifications(&s, path, true));
    memset(&loaded, 0, sizeof(loaded));
    assert(spiral_db_load_notifications(&loaded, path) && loaded.count == SPIRAL_NOTIFY_MAX);

    /* Turning saving off deletes what is stored. */
    assert(spiral_db_save_notifications(&loaded, path, false));
    memset(&s, 0, sizeof(s));
    assert(spiral_db_load_notifications(&s, path) && s.count == 0);

    struct spiral_config cfg, saved;
    spiral_config_init_defaults(&cfg);
    assert(cfg.save_notifications);
    cfg.save_notifications = false;
    char conf[128];
    snprintf(conf, sizeof(conf), "%s/spiral.conf", dir);
    assert(spiral_config_save(&cfg, conf));
    spiral_config_init_defaults(&saved);
    assert(spiral_config_load(&saved, conf) && !saved.save_notifications);

    unlink(conf);
    unlink(path);
    assert(!rmdir(dir));
    puts("PASS: test_notification_history");
}

static void test_display_settings(void) {
    struct spiral_config cfg, loaded;
    spiral_config_init_defaults(&cfg);
    spiral_config_init_defaults(&loaded);
    const char *tmp = "/tmp/spiral_test_display.conf";
    assert(loaded.scale == 0.0);
    cfg.scale = 1.5;
    assert(spiral_config_save(&cfg, tmp));
    assert(spiral_config_load(&loaded, tmp));
    assert(loaded.scale == 1.5);
    assert(spiral_normalize_scale(9.0) == 3.0 && spiral_normalize_scale(-1.0) == 0.0);
    unlink(tmp);
    printf("PASS: test_display_settings\n");
}

static void test_weather(void) {
    char out[128];
    assert(spiral_weather_parse("+24°C Partly cloudy\n", out, sizeof(out)));
    assert(strcmp(out, "24°C Partly cloudy") == 0);
    assert(spiral_weather_parse("-3°C Snow", out, sizeof(out)) && strcmp(out, "-3°C Snow") == 0);
    assert(!spiral_weather_parse("", out, sizeof(out)));
    assert(!spiral_weather_parse("location not found: 5°", out, sizeof(out)));
    assert(!spiral_weather_parse("<html>°", out, sizeof(out)));
    assert(!spiral_weather_parse("24\n°C", out, sizeof(out)));
    assert(!spiral_weather_parse("24°C Partly cloudy", out, 8));

    assert(spiral_weather_url("New York/?x", out, sizeof(out)));
    assert(strcmp(out, "https://wttr.in/New%20York%2F%3Fx?format=%25t+%25C") == 0);

    /* Off, or on without a place: nothing is started. */
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    struct spiral_weather w = {0};
    snprintf(cfg.weather_location, sizeof(cfg.weather_location), "Chennai");
    assert(!spiral_weather_tick(&w, &cfg) && atomic_load(&w.state) == 0);
    cfg.weather_fetch = true;
    snprintf(cfg.weather_location, sizeof(cfg.weather_location), "Local");
    assert(!spiral_weather_tick(&w, &cfg) && atomic_load(&w.state) == 0);
    cfg.weather_location[0] = '\0';
    assert(!spiral_weather_tick(&w, &cfg) && atomic_load(&w.state) == 0);
    spiral_weather_finish(&w);
    printf("PASS: test_weather\n");
}

static void test_lock_settings(void) {
    struct spiral_config cfg, loaded;
    spiral_config_init_defaults(&cfg);
    spiral_config_init_defaults(&loaded);
    const char *tmp = "/tmp/spiral_test_lock.conf";
    assert(loaded.lock_after_min == 10);
    cfg.lock_after_min = 30;
    assert(spiral_config_save(&cfg, tmp));
    assert(spiral_config_load(&loaded, tmp));
    assert(loaded.lock_after_min == 30);
    assert(spiral_normalize_lock_after(-5) == 0 && spiral_normalize_lock_after(999) == 240);
    unlink(tmp);
    printf("PASS: test_lock_settings\n");
}

static void test_media_keys(void) {
    assert(spiral_media_key_for_sym(XKB_KEY_XF86AudioRaiseVolume) == MKEY_VOL_UP);
    assert(spiral_media_key_for_sym(XKB_KEY_XF86AudioMicMute) == MKEY_MIC_MUTE);
    assert(spiral_media_key_for_sym(XKB_KEY_XF86MonBrightnessDown) == MKEY_BRIGHT_DOWN);
    assert(spiral_media_key_for_sym(XKB_KEY_a) == MKEY_NONE);
    assert(spiral_media_key_allowed_locked(MKEY_MUTE) && spiral_media_key_allowed_locked(MKEY_PLAY));
    assert(!spiral_media_key_allowed_locked(MKEY_MIC_MUTE) && !spiral_media_key_allowed_locked(MKEY_NEXT));
    assert(spiral_media_key_repeats(MKEY_VOL_DOWN) && !spiral_media_key_repeats(MKEY_MUTE));
    assert(strstr(SPIRAL_CMD_VOL_UP, "-l 1.0"));

    int pct = 0;
    bool muted = true;
    assert(spiral_parse_volume("Volume: 0.45\n", &pct, &muted) && pct == 45 && !muted);
    assert(spiral_parse_volume("Volume: 1.00 [MUTED]\n", &pct, &muted) && pct == 100 && muted);
    assert(!spiral_parse_volume("", &pct, &muted) && !spiral_parse_volume("Volume: x", &pct, &muted));

    assert(spiral_brightness_step(500, 1000, 1) == 550);
    assert(spiral_brightness_step(990, 1000, 1) == 1000);
    assert(spiral_brightness_step(20, 1000, -1) == 10);
    assert(spiral_brightness_step(1, 7, -1) == 1);
    assert(spiral_brightness_step(0, 7, 1) == 1);
    assert(spiral_brightness_step(5, 0, 1) == 0);

    char root[] = "/tmp/spiral_test_bl_XXXXXX";
    assert(mkdtemp(root));
    const char *devs[][2] = {{"raw0", "raw"}, {"fw0", "firmware"}, {"plat0", "platform"}};
    char path[512], name[64];
    long cur = 0, max = 0;
    assert(!spiral_backlight_read(root, name, sizeof(name), &cur, &max));
    for (int i = 0; i < 3; i++) {
        const char *files[][2] = {{"type", devs[i][1]}, {"brightness", "40"}, {"max_brightness", "100"}};
        snprintf(path, sizeof(path), "%s/%s", root, devs[i][0]);
        assert(mkdir(path, 0700) == 0);
        for (int j = 0; j < 3; j++) {
            snprintf(path, sizeof(path), "%s/%s/%s", root, devs[i][0], files[j][0]);
            FILE *fp = fopen(path, "w");
            assert(fp);
            fprintf(fp, "%s\n", files[j][1]);
            fclose(fp);
        }
    }
    assert(spiral_backlight_read(root, name, sizeof(name), &cur, &max));
    assert(strcmp(name, "fw0") == 0 && cur == 40 && max == 100);
    for (int i = 0; i < 3; i++) {
        const char *files[] = {"type", "brightness", "max_brightness"};
        for (int j = 0; j < 3; j++) {
            snprintf(path, sizeof(path), "%s/%s/%s", root, devs[i][0], files[j]);
            unlink(path);
        }
        snprintf(path, sizeof(path), "%s/%s", root, devs[i][0]);
        rmdir(path);
    }
    rmdir(root);
    printf("PASS: test_media_keys\n");
}

static int cell_titled(const struct spiral_app_state *app, const char *title) {
    for (int i = 0; i < app->cell_count; i++) {
        if (strcmp(app->cells[i].spec.title, title) == 0) return i;
    }
    return -1;
}

/* Only the emitted result is checked: nothing here talks to logind. */
static void test_power_actions(void) {
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    static struct spiral_widget_store store;
    static struct spiral_app_state app;
    spiral_apps_open(&app, SPIRAL_APP_SYSTEM, &cfg, &store);
    int lock = cell_titled(&app, "Lock"), suspend = cell_titled(&app, "Suspend");
    int restart = cell_titled(&app, "Restart"), off = cell_titled(&app, "Shut down");
    assert(lock > 0 && suspend > 0 && restart > 0 && off > 0);
    const unsigned power = APP_RES_SUSPEND | APP_RES_REBOOT | APP_RES_POWEROFF;

    assert(spiral_apps_activate_rank(&app, &cfg, &store, suspend).flags == APP_RES_SUSPEND);

    assert(!(spiral_apps_activate_rank(&app, &cfg, &store, restart).flags & power));
    assert(strcmp(app.cells[restart].spec.title, "Press again") == 0);
    assert(strcmp(app.cells[restart].spec.subline, "to restart") == 0);
    assert(spiral_apps_activate_rank(&app, &cfg, &store, restart).flags == APP_RES_REBOOT);
    assert(strcmp(app.cells[restart].spec.title, "Restart") == 0);

    /* A different tile disarms the first. */
    spiral_apps_activate_rank(&app, &cfg, &store, restart);
    assert(!(spiral_apps_activate_rank(&app, &cfg, &store, off).flags & power));
    assert(strcmp(app.cells[restart].spec.title, "Restart") == 0);
    assert(!(spiral_apps_activate_rank(&app, &cfg, &store, restart).flags & power));

    /* So does time. */
    spiral_apps_activate_rank(&app, &cfg, &store, off);
    app.confirm_until = time(NULL) - 1;
    assert(!(spiral_apps_activate_rank(&app, &cfg, &store, off).flags & power));
    assert(spiral_apps_activate_rank(&app, &cfg, &store, off).flags == APP_RES_POWEROFF);

    assert(cfg.screen_off_min == 15);
    assert(spiral_screen_off_after(15, false) == 900 && spiral_screen_off_after(15, true) == 30);
    assert(spiral_screen_off_after(0, false) == 0 && spiral_screen_off_after(0, true) == 0);
    assert(spiral_normalize_screen_off(-1) == 0 && spiral_normalize_screen_off(999) == 240);
    const char *tmp = "/tmp/spiral_test_screen.conf";
    cfg.screen_off_min = 45;
    assert(spiral_config_save(&cfg, tmp));
    struct spiral_config loaded;
    spiral_config_init_defaults(&loaded);
    assert(spiral_config_load(&loaded, tmp) && loaded.screen_off_min == 45);
    unlink(tmp);
    printf("PASS: test_power_actions\n");
}

static xkb_keysym_t keymap_sym(struct xkb_keymap *keymap, const char *key) {
    const xkb_keysym_t *syms = NULL;
    xkb_keycode_t code = xkb_keymap_key_by_name(keymap, key);
    assert(xkb_keymap_key_get_syms_by_level(keymap, code, 0, 0, &syms) == 1);
    return syms[0];
}

static void test_input_config(void) {
    char tmp[] = "/tmp/spiral_test_input.conf";
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    assert(cfg.input.repeat_rate == 25 && cfg.input.repeat_delay == 450);
    assert(cfg.input.kb_options[0] == '\0');

    FILE *fp = fopen(tmp, "w");
    assert(fp);
    fputs("[input]\nkb_layout = us,de\nkb_variant = ,nodeadkeys\n"
          "kb_options = ctrl:nocaps,grp:alt_shift_toggle\n"
          "repeat_rate = 900\nrepeat_delay = 1\n", fp);
    fclose(fp);
    assert(spiral_config_load(&cfg, tmp));
    assert(cfg.input.repeat_rate == 200 && cfg.input.repeat_delay == 100);

    /* Saving from Settings must keep the keyboard section. */
    assert(spiral_config_save(&cfg, tmp));
    struct spiral_config cfg2;
    spiral_config_init_defaults(&cfg2);
    assert(spiral_config_load(&cfg2, tmp));
    assert(strcmp(cfg2.input.kb_layout, "us,de") == 0);
    assert(strcmp(cfg2.input.kb_variant, ",nodeadkeys") == 0);
    assert(strcmp(cfg2.input.kb_options, "ctrl:nocaps,grp:alt_shift_toggle") == 0);

    bool fell_back = true;
    struct xkb_keymap *keymap = spiral_input_compile_keymap(&cfg2.input, &fell_back);
    assert(keymap && !fell_back);
    assert(keymap_sym(keymap, "CAPS") == XKB_KEY_Control_L);
    assert(xkb_keymap_num_layouts(keymap) == 2);
    xkb_keymap_unref(keymap);

    snprintf(cfg2.input.kb_layout, sizeof(cfg2.input.kb_layout), "no_such_layout");
    keymap = spiral_input_compile_keymap(&cfg2.input, &fell_back);
    assert(keymap && fell_back);
    xkb_keymap_unref(keymap);
    unlink(tmp);
    printf("test_input_config passed\n");
}

/* A stand-in for dbus-update-activation-environment records what it is given. */
static void test_session_export(void) {
    char dir[] = "/tmp/spiral-session-XXXXXX";
    assert(mkdtemp(dir));
    char tool[256], log[256];
    snprintf(tool, sizeof(tool), "%s/dbus-update-activation-environment", dir);
    snprintf(log, sizeof(log), "%s/args", dir);
    FILE *fp = fopen(tool, "w");
    assert(fp);
    fprintf(fp, "#!/bin/sh\necho \"$@\" > '%s'\n", log);
    fclose(fp);
    assert(chmod(tool, 0700) == 0);

    char *old_path = strdup(getenv("PATH"));
    setenv("PATH", dir, 1);
    setenv("WAYLAND_DISPLAY", "wayland-test", 1);
    unsetenv("DISPLAY");
    setenv("XDG_CURRENT_DESKTOP", "spiral", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_SESSION_DESKTOP", "spiral", 1);

    spiral_session_export_env(false);
    assert(waitpid(-1, NULL, 0) < 0);
    assert(access(log, F_OK) != 0);

    spiral_session_export_env(true);
    int status;
    assert(waitpid(-1, &status, 0) > 0 && WIFEXITED(status) && !WEXITSTATUS(status));
    char line[256] = "";
    fp = fopen(log, "r");
    assert(fp && fgets(line, sizeof(line), fp));
    fclose(fp);
    assert(strcmp(line, "--systemd WAYLAND_DISPLAY XDG_CURRENT_DESKTOP "
                        "XDG_SESSION_TYPE XDG_SESSION_DESKTOP\n") == 0);

    setenv("PATH", old_path, 1);
    free(old_path);
    unlink(log);
    unlink(tool);
    rmdir(dir);
    printf("test_session_export passed\n");
}

static void test_score_breakdown(void) {
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    static struct spiral_learner l;
    static struct spiral_widget_store w;
    memset(&w, 0, sizeof(w));
    w.sys.battery_pct = 10;
    spiral_learner_init(&l, &cfg);
    time_t now = time(NULL);
    size_t sys = 0;
    while (cfg.widgets[sys].kind != WIDGET_SYSTEM) sys++;
    for (size_t i = 0; i < cfg.widget_count; i++) w.data[i].urgency = 0.25;
    w.data[sys].urgency = 0.95;
    for (int i = 0; i < 6; i++) spiral_learner_record_click(&l, sys, now);
    spiral_learner_toggle_pin(&l, sys, now);
    cfg.llm.provider = LLM_PROVIDER_OLLAMA;
    const char *ids[] = {cfg.widgets[sys].id};
    double scores[] = {0.99};
    const char *hints[] = {""};
    spiral_learner_apply_llm(&l, &cfg, ids, scores, hints, 1, "");
    spiral_learner_rank(&l, &cfg, &w, now);

    for (size_t i = 0; i < cfg.widget_count; i++) {
        if (!cfg.widgets[i].enabled) continue;
        struct spiral_score sc;
        assert(spiral_learner_score(&l, &cfg, &w, i, now, &sc));
        double sum = 0.0;
        for (int k = 0; k < SCORE_TERMS; k++) sum += sc.part[k];
        assert(fabs(sum - sc.final) < 1e-9);
        assert(sc.final == l.stats[i].final_score);
    }

    struct spiral_score sc;
    struct spiral_reason r[SPIRAL_MAX_REASONS];
    spiral_learner_score(&l, &cfg, &w, sys, now, &sc);
    size_t n = spiral_learner_explain(&sc, &cfg, &w, sys, r, SPIRAL_MAX_REASONS);
    assert(n > 2 && !strcmp(r[0].text, "You pinned it"));
    double share = 0.0;
    bool low = false, model = false;
    for (size_t i = 0; i < n; i++) {
        share += r[i].share;
        low |= !strcmp(r[i].text, "Battery is low");
        model |= !strcmp(r[i].text, "Suggested by the model");
        if (i) assert(fabs(r[i - 1].value) >= fabs(r[i].value));
    }
    assert(low && model && fabs(share - 1.0) < 1e-9);

    spiral_learner_toggle_pin(&l, sys, now);
    spiral_learner_demote(&l, sys, now);
    scores[0] = 0.0;
    spiral_learner_apply_llm(&l, &cfg, ids, scores, hints, 1, "");
    spiral_learner_score(&l, &cfg, &w, sys, now, &sc);
    n = spiral_learner_explain(&sc, &cfg, &w, sys, r, SPIRAL_MAX_REASONS);
    bool out_pin = false, lower = false;
    for (size_t i = 0; i < n; i++) {
        out_pin |= !strcmp(r[i].text, "You moved it outward") && r[i].value < 0;
        lower |= !strcmp(r[i].text, "The model ranks it lower") && r[i].value < 0;
    }
    assert(out_pin && lower);
    assert(!spiral_learner_score(&l, &cfg, &w, cfg.widget_count, now, &sc));

    static struct spiral_screen_spec screen;
    spiral_why_build_screen(&cfg, (int)sys, 2, 9, r, n, &screen);
    assert(screen.tile_count == (int)n + 1);
    assert(!strcmp(screen.tiles[0].subline, "Rank 3 of 9"));
    assert(screen.tiles[1].meter > 0.0 && screen.tiles[1].wrap_title);
    printf("PASS: test_score_breakdown\n");
}

static size_t parse_actions(const char *json, struct spiral_action_proposal *out) {
    struct json_object *j = json_tokener_parse(json);
    size_t n = spiral_actions_parse(j, out, SPIRAL_MAX_ACTIONS);
    if (j) json_object_put(j);
    return n;
}

static void test_ai_actions(void) {
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    struct spiral_desktop_entry apps[2] = {
        {.desktop_id = "org.mozilla.firefox", .name = "Firefox Web Browser", .exec = "firefox"},
        {.desktop_id = "evil", .name = "Line\nBreak\xe2\x80\xae", .exec = "evil --x"},
    };
    struct spiral_action_proposal p[SPIRAL_MAX_ACTIONS];
    struct spiral_action a;

    /* Wrong shapes, types and unknown names never become proposals. */
    static const char *bad[] = {
        "null", "{}", "\"open_app\"", "[null, 1, \"x\", []]",
        "[{\"type\":\"exec\",\"id\":\"clock\"}]",
        "[{\"type\":\"open_widget\"}]",
        "[{\"type\":\"open_widget\",\"id\":5}]",
        "[{\"type\":\"open_widget\",\"id\":null}]",
        "[{\"type\":\"open_widget\",\"id\":\"\"}]",
        "[{\"type\":\"open_widget\",\"id\":\"clock\",\"cmd\":\"rm -rf ~\"}]",
        "[{\"type\":\"open_app\",\"id\":\"a\\u0000b\"}]",
        "[{\"type\":\"open_app\",\"id\":\"a\\nb\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":null}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":[1]}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":{}}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":NaN}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":Infinity}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":1e308}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":99999999999999999999}]",
        "[{\"type\":\"set_setting\",\"key\":\"accent\",\"value\":\"#000000;rm -rf ~ && x\"}]",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) assert(parse_actions(bad[i], p) == 0);

    char huge[9000];
    int off = snprintf(huge, sizeof(huge), "[{\"type\":\"open_widget\",\"id\":\"");
    memset(huge + off, 'a', 8000);
    strcpy(huge + off + 8000, "\"}]");
    assert(parse_actions(huge, p) == 0);
    assert(parse_actions("[{\"type\":\"open_widget\",\"id\":\"a\"},{\"type\":\"open_widget\",\"id\":\"b\"},"
                         "{\"type\":\"open_widget\",\"id\":\"c\"},{\"type\":\"open_widget\",\"id\":\"d\"}]",
                         p) == SPIRAL_MAX_ACTIONS);

    /* Well formed but not allowed here. */
    static const char *refused[] = {
        "[{\"type\":\"open_widget\",\"id\":\"clock; reboot\"}]",
        "[{\"type\":\"open_app\",\"id\":\"../../bin/sh\"}]",
        "[{\"type\":\"open_app\",\"id\":\"firefox\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"lock_after_min\",\"value\":0}]",
        "[{\"type\":\"set_setting\",\"key\":\"app_cmd\",\"value\":\"sh\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"endpoint\",\"value\":\"https://x.y\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"api_key\",\"value\":\"k\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"provider\",\"value\":\"openai\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"wallpaper\",\"value\":\"/etc/x\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"vim_keys\",\"value\":\"true\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"vim_keys\",\"value\":1}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":2.5}]",
        "[{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":\"2\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"cell_shape\",\"value\":\"star\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"scale\",\"value\":99}]",
        "[{\"type\":\"set_setting\",\"key\":\"accent\",\"value\":\"red\"}]",
        "[{\"type\":\"set_setting\",\"key\":\"cell_shape\",\"value\":\"rounded\"}]", /* no change */
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        assert(parse_actions(refused[i], p) == 1);
        assert(!spiral_actions_validate(&cfg, apps, 2, &p[0], &a));
    }

    assert(parse_actions("[{\"type\":\"set_setting\",\"key\":\"cell_shape\",\"value\":\"circle\"},"
                         "{\"type\":\"set_setting\",\"key\":\"blur\",\"value\":500},"
                         "{\"type\":\"set_setting\",\"key\":\"vim_keys\",\"value\":true}]", p) == 3);
    struct spiral_action all[SPIRAL_MAX_ACTIONS];
    assert(spiral_actions_validate_all(&cfg, apps, 2, p, 3, all) == 3);
    assert(!strncmp(all[0].label, "Set Cell shape to ", 18) && strstr(all[0].label, "ircle"));
    assert(strstr(all[0].label, "(now ") && strstr(all[1].label, "40")); /* clamped */
    assert(cfg.theme.cell_shape == CELL_SHAPE_ROUNDED && !cfg.vim_keys); /* preview only */

    p[1] = p[0];
    assert(spiral_actions_validate_all(&cfg, apps, 2, p, 2, all) == 1); /* duplicate */

    assert(parse_actions("[{\"type\":\"open_app\",\"id\":\"org.mozilla.firefox\"},"
                         "{\"type\":\"open_app\",\"id\":\"evil\"},"
                         "{\"type\":\"open_widget\",\"id\":\"terminal\"}]", p) == 3);
    assert(spiral_actions_validate_all(&cfg, apps, 2, p, 3, all) == 3);
    assert(!strcmp(all[0].label, "Launch Firefox Web Browser (runs: firefox)"));
    assert(!strchr(all[1].label, '\n') && !strstr(all[1].label, "\xe2\x80\xae"));
    assert(strstr(all[2].label, "runs: "));
    cfg.widgets[all[2].widget_idx].enabled = false;
    assert(!spiral_actions_validate(&cfg, apps, 2, &p[2], &a));
    cfg.widgets[all[2].widget_idx].enabled = true;

    static struct spiral_screen_spec screen;
    spiral_actions_build_screen(all, 3, "Summary", &screen);
    assert(screen.tile_count == 5 && screen.has_center_input && screen.center_input.read_only);
    assert(screen.tiles[1].long_title == all[0].label);
    assert(!strcmp(screen.tiles[4].title, "Cancel"));

    char ctx[4096];
    snprintf(cfg.llm.api_key, sizeof(cfg.llm.api_key), "sk-secret");
    spiral_actions_prompt_context(&cfg, apps, 2, "open firefox please", ctx, sizeof(ctx));
    assert(strstr(ctx, "cell_shape=") && strstr(ctx, "widget ids: ") &&
           strstr(ctx, "org.mozilla.firefox (Firefox Web Browser)"));
    assert(!strstr(ctx, "evil") && !strstr(ctx, "sk-secret") && !strstr(ctx, "lock_after"));
    spiral_actions_prompt_context(&cfg, apps, 2, "make tiles round", ctx, sizeof(ctx));
    assert(!strstr(ctx, "installed apps"));
    spiral_actions_prompt_context(&cfg, apps, 2, "open firefox", ctx, 40);
    assert(strlen(ctx) < 40);
    printf("PASS: test_ai_actions\n");
}

static void test_screenshot_dir(void) {
    char out[256];
    assert(spiral_screenshot_dir("/h", NULL, NULL, out, sizeof(out)));
    assert(!strcmp(out, "/h/Pictures/Screenshots"));
    assert(spiral_screenshot_dir("/h", "/env/pics", "XDG_PICTURES_DIR=\"$HOME/x\"\n", out, sizeof(out)));
    assert(!strcmp(out, "/env/pics/Screenshots"));
    assert(spiral_screenshot_dir("/h", "relative", "# c\nXDG_PICTURES_DIR=\"$HOME/Bilder\"\n", out, sizeof(out)));
    assert(!strcmp(out, "/h/Bilder/Screenshots"));
    assert(spiral_screenshot_dir("/h", NULL, "XDG_PICTURES_DIR=\"/mnt/p\"", out, sizeof(out)));
    assert(!strcmp(out, "/mnt/p/Screenshots"));
    /* Disabled, relative and unterminated entries fall back. */
    assert(spiral_screenshot_dir("/h", "", "XDG_PICTURES_DIR=\"$HOME/\"\nXDG_PICTURES_DIR=\"rel\"\nXDG_PICTURES_DIR=\"/x", out, sizeof(out)));
    assert(!strcmp(out, "/h/Pictures/Screenshots"));
    assert(!spiral_screenshot_dir(NULL, NULL, NULL, out, sizeof(out)));
    assert(!spiral_screenshot_dir("/h", NULL, NULL, out, 8));
    printf("test_screenshot_dir passed\n");
}

static void test_pointer_config(void) {
    char tmp[] = "/tmp/spiral_test_pointer.conf";
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    assert(cfg.input.sensitivity == 0.0 && cfg.input.accel_profile == ACCEL_PROFILE_DEFAULT);
    assert(!cfg.input.natural_scroll && !cfg.input.left_handed && !cfg.input.clickfinger_behavior);
    assert(!cfg.input.touchpad_natural_scroll && cfg.input.tap_to_click && cfg.input.disable_while_typing);
    assert(cfg.input.scroll_factor == 1.0 && cfg.input.touchpad_scroll_factor == 1.0);

    FILE *fp = fopen(tmp, "w");
    assert(fp);
    fputs("[input]\nsensitivity = 5\naccel_profile = flat\nnatural_scroll = true\n"
          "left_handed = true\nscroll_factor = 0\ntouchpad_natural_scroll = true\n"
          "tap_to_click = false\ndisable_while_typing = false\n"
          "touchpad_scroll_factor = 99\nclickfinger_behavior = true\n", fp);
    fclose(fp);
    assert(spiral_config_load(&cfg, tmp));
    assert(cfg.input.sensitivity == 1.0 && cfg.input.accel_profile == ACCEL_PROFILE_FLAT);
    assert(cfg.input.scroll_factor == SPIRAL_SCROLL_FACTOR_MIN);
    assert(cfg.input.touchpad_scroll_factor == SPIRAL_SCROLL_FACTOR_MAX);
    assert(spiral_normalize_sensitivity(-7) == -1.0 && spiral_normalize_sensitivity(NAN) == 0.0);
    assert(spiral_normalize_scroll_factor(NAN) == 1.0);
    assert(spiral_accel_profile_from_str("bogus") == ACCEL_PROFILE_DEFAULT);

    assert(spiral_config_save(&cfg, tmp));
    struct spiral_config cfg2;
    spiral_config_init_defaults(&cfg2);
    assert(spiral_config_load(&cfg2, tmp));
    assert(cfg2.input.sensitivity == 1.0 && cfg2.input.accel_profile == ACCEL_PROFILE_FLAT);
    assert(cfg2.input.natural_scroll && cfg2.input.left_handed && cfg2.input.clickfinger_behavior);
    assert(cfg2.input.touchpad_natural_scroll && !cfg2.input.tap_to_click && !cfg2.input.disable_while_typing);
    assert(cfg2.input.scroll_factor == SPIRAL_SCROLL_FACTOR_MIN);
    assert(cfg2.input.touchpad_scroll_factor == SPIRAL_SCROLL_FACTOR_MAX);

    /* A blank profile survives a round trip as the device default. */
    cfg2.input.accel_profile = ACCEL_PROFILE_DEFAULT;
    assert(spiral_config_save(&cfg2, tmp));
    cfg.input.accel_profile = ACCEL_PROFILE_FLAT;
    assert(spiral_config_load(&cfg, tmp));
    assert(cfg.input.accel_profile == ACCEL_PROFILE_DEFAULT);

    /* Settings: Input view, toggles, steps and editor. */
    spiral_config_init_defaults(&cfg);
    snprintf(cfg.config_path, sizeof(cfg.config_path), "%s", tmp);
    static struct spiral_settings st;
    spiral_settings_init(&st, &cfg);
    spiral_settings_set_view(&st, &cfg, SVIEW_INPUT, -1);
    assert(st.cell_count == 12); /* hub, ten settings, Back */

    spiral_settings_set_search(&st, &cfg, "tap_to_click");
    assert(st.match_count == 1);
    assert(spiral_settings_activate_rank(&st, &cfg, 1) & SETTINGS_CHG_CONFIG);
    assert(!cfg.input.tap_to_click);

    spiral_settings_set_search(&st, &cfg, "accel_profile");
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(cfg.input.accel_profile == ACCEL_PROFILE_FLAT);
    spiral_settings_step_rank(&st, &cfg, 1, -1);
    assert(cfg.input.accel_profile == ACCEL_PROFILE_DEFAULT);

    spiral_settings_set_search(&st, &cfg, "sensitivity");
    spiral_settings_step_rank(&st, &cfg, 1, -1);
    assert(fabs(cfg.input.sensitivity + 0.1) < 1e-9);
    spiral_settings_activate_rank(&st, &cfg, 1);
    assert(st.editing && strcmp(st.edit_buf, "-0.10") == 0);
    spiral_settings_step_edit(&st, &cfg, +1);
    spiral_settings_step_edit(&st, &cfg, +1);
    assert(spiral_settings_commit_edit(&st, &cfg) & SETTINGS_CHG_CONFIG);
    assert(fabs(cfg.input.sensitivity - 0.1) < 1e-9);

    spiral_settings_set_search(&st, &cfg, "touchpad_scroll_factor");
    assert(st.match_count == 1);
    spiral_settings_activate_rank(&st, &cfg, 1);
    snprintf(st.edit_buf, sizeof(st.edit_buf), "fast");
    assert(spiral_settings_commit_edit(&st, &cfg) == SETTINGS_CHG_NONE && st.status_is_error);
    snprintf(st.edit_buf, sizeof(st.edit_buf), "2.5");
    spiral_settings_commit_edit(&st, &cfg);
    assert(cfg.input.touchpad_scroll_factor == 2.5 && cfg.input.scroll_factor == 1.0);
    unlink(tmp);
    printf("test_pointer_config passed\n");
}

static void test_switcher(void) {
    struct spiral_switcher_entry e[] = {
        {0, 4, "new"}, {3, 1, "prev"}, {0, 3, "older-new"}, {7, 2, "current"},
    };
    spiral_switcher_sort(e, 4);
    assert(!strcmp(e[0].window, "current") && !strcmp(e[1].window, "prev"));
    assert(!strcmp(e[2].window, "older-new") && !strcmp(e[3].window, "new"));

    assert(spiral_switcher_initial_rank(0, false, false) == -1);
    assert(spiral_switcher_initial_rank(1, true, false) == -1);
    assert(spiral_switcher_initial_rank(1, false, false) == 0); /* from Home */
    assert(spiral_switcher_initial_rank(5, true, false) == 1);
    assert(spiral_switcher_initial_rank(5, false, false) == 0);
    assert(spiral_switcher_initial_rank(5, true, true) == 4);

    assert(spiral_switcher_reselect(2, 4, 5) == 2); /* selection moved */
    assert(spiral_switcher_reselect(-1, 2, 5) == 2); /* closed: same slot */
    assert(spiral_switcher_reselect(-1, 4, 4) == 3); /* closed the last one */
    assert(spiral_switcher_reselect(-1, 0, 0) == -1);

    static struct spiral_switcher_window w[SPIRAL_MAX_CELLS + 1];
    static struct spiral_screen_spec s;
    snprintf(w[0].title, sizeof(w[0].title), "two\nlines");
    snprintf(w[0].app_name, sizeof(w[0].app_name), "Editor");
    w[0].current = true;
    for (int i = 0; i < 40; i++) strcat(w[1].title, "\xc3\xa9");
    spiral_switcher_build_screen(w, 3, 1, true, &s);
    assert(s.tile_count == 3 && s.selected_rank == 1 && s.active_is_keyboard);
    assert(!strcmp(s.tiles[0].title, "two lines") && !strcmp(s.tiles[0].subline, "Editor"));
    assert(s.tiles[0].has_dot && !s.tiles[1].has_dot);
    assert(!strcmp(s.tiles[2].title, "Window"));
    size_t len = strlen(s.tiles[1].title);
    assert(len > 0 && len % 2 == 0); /* no split UTF-8 character */
    spiral_switcher_build_screen(w, SPIRAL_MAX_CELLS + 1, 0, false, &s);
    assert(s.tile_count == SPIRAL_MAX_CELLS);
}

static void test_popup_place(void) {
    int x, y;
    spiral_popup_place(0, 0, 800, 600, 100, 50, 20, 200, 80, &x, &y);
    assert(x == 100 && y == 70);
    spiral_popup_place(0, 0, 800, 600, 700, 570, 20, 200, 80, &x, &y);
    assert(x == 600 && y == 490); /* flipped above the cursor, pulled left */
    spiral_popup_place(800, 0, 800, 100, 790, 40, 20, 200, 300, &x, &y);
    assert(x == 800 && y == 0); /* larger than the space: pinned to the output */
    printf("PASS: test_popup_place\n");
}

/* Indic XKB layouts type into Spiral's editors; backspace removes a character. */
static void test_indic_input(void) {
    struct spiral_config cfg;
    spiral_config_init_defaults(&cfg);
    snprintf(cfg.input.kb_layout, sizeof(cfg.input.kb_layout), "in");
    snprintf(cfg.input.kb_variant, sizeof(cfg.input.kb_variant), "tam");
    bool fell_back = true;
    struct xkb_keymap *keymap = spiral_input_compile_keymap(&cfg.input, &fell_back);
    assert(keymap && !fell_back);
    char ch[8];
    assert(xkb_keysym_to_utf8(keymap_sym(keymap, "AC08"), ch, sizeof(ch)) == 4);
    assert((unsigned char)ch[0] == 0xe0); /* a Tamil code point, three bytes */
    xkb_keymap_unref(keymap);

    struct spiral_settings st;
    spiral_settings_init(&st, &cfg);
    struct spiral_universal_search us;
    spiral_search_init(&us);
    spiral_search_open(&us, &cfg, &st);
    spiral_search_append(&us, &cfg, &st, "\xe0\xae\x95");
    spiral_search_append(&us, &cfg, &st, ch);
    assert(us.query_len == 6);
    spiral_search_backspace(&us, &cfg, &st);
    assert(!strcmp(us.query, "\xe0\xae\x95"));
    spiral_search_close(&us);

    struct spiral_widget_store store;
    spiral_widgets_init(&store);
    struct spiral_app_state app = {0};
    cfg.notes_path[0] = '\0';
    spiral_apps_open(&app, SPIRAL_APP_NOTES, &cfg, &store);
    spiral_apps_begin_search(&app);
    spiral_apps_input_append(&app, &cfg, &store, "\xe0\xae\x95");
    spiral_apps_input_append(&app, &cfg, &store, ch);
    spiral_apps_input_backspace(&app, &cfg, &store);
    assert(!strcmp(app.search_query, "\xe0\xae\x95"));
    spiral_apps_close(&app);
    printf("PASS: test_indic_input\n");
}

int main(void) {
    test_popup_place();
    test_indic_input();
    test_session_export();
    test_screenshot_dir();
    test_pointer_config();
    test_input_config();
    test_cli_providers();
    test_security_boundaries();
    test_max_cells();
    test_layout_hit_test();
    test_centered_spiral();
    test_sparse_spiral();
    test_fixed_cell_size();
    test_learner_ranking_and_persistence();
    test_config_roundtrip_and_widgets();
    test_settings_search_and_editing();
    test_design_system_essential_apps();
    test_universal_search();
    test_auto_add_apps();
    test_notifications();
    test_notification_actions();
    test_notification_history();
    test_display_settings();
    test_lock_settings();
    test_weather();
    test_media_keys();
    test_power_actions();
    test_score_breakdown();
    test_ai_actions();
    test_switcher();
    printf("\nAll Spiral unit tests passed!\n");
    return 0;
}
