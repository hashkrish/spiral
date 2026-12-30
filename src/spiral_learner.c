#include "spiral_learner.h"
#include "spiral_db.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static void record_event_ext(struct spiral_learner *l, time_t now,
                             const char *kind, const char *widget_id,
                             const char *note, double value,
                             const char *app_id, const char *win_title, int idle_sec) {
    struct spiral_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.ts = now;
    safe_copy(ev.kind, sizeof(ev.kind), kind);
    safe_copy(ev.widget_id, sizeof(ev.widget_id), widget_id);
    safe_copy(ev.note, sizeof(ev.note), note);
    ev.value = value;
    safe_copy(ev.app_id, sizeof(ev.app_id), app_id);
    safe_copy(ev.win_title, sizeof(ev.win_title), win_title);
    ev.idle_sec = idle_sec;

    l->events[l->event_head] = ev;
    l->event_head = (l->event_head + 1) % SPIRAL_MAX_EVENTS;
    if (l->event_count < SPIRAL_MAX_EVENTS) l->event_count++;

    if (l->pending_event_count < SPIRAL_MAX_PENDING_ROWS) {
        l->pending_events[l->pending_event_count++] = ev;
    } else {
        /* Keep newest rows if unsaved queue fills during long burst */
        memmove(l->pending_events, l->pending_events + 1,
                (SPIRAL_MAX_PENDING_ROWS - 1) * sizeof(l->pending_events[0]));
        l->pending_events[SPIRAL_MAX_PENDING_ROWS - 1] = ev;
    }
}

static void record_event(struct spiral_learner *l, time_t now,
                         const char *kind, const char *widget_id,
                         const char *note, double value) {
    record_event_ext(l, now, kind, widget_id, note, value,
                     l->active_app_id, l->active_win_title, l->last_idle_sec);
}

static void record_transition(struct spiral_learner *l, const char *from_id,
                              const char *to_id, time_t now) {
    if (!from_id || !from_id[0] || !to_id || !to_id[0]) return;
    if (strcmp(from_id, to_id) == 0) return;

    for (size_t i = 0; i < l->transition_count; i++) {
        if (strcmp(l->transitions[i].from_id, from_id) == 0 &&
            strcmp(l->transitions[i].to_id, to_id) == 0) {
            l->transitions[i].count++;
            l->transitions[i].last_ts = now;
            return;
        }
    }

    if (l->transition_count < SPIRAL_MAX_TRANSITIONS) {
        struct spiral_transition *tr = &l->transitions[l->transition_count++];
        safe_copy(tr->from_id, sizeof(tr->from_id), from_id);
        safe_copy(tr->to_id, sizeof(tr->to_id), to_id);
        tr->count = 1;
        tr->last_ts = now;
        return;
    }

    /* Replace least-used oldest slot */
    size_t victim = 0;
    for (size_t i = 1; i < l->transition_count; i++) {
        if (l->transitions[i].count < l->transitions[victim].count ||
            (l->transitions[i].count == l->transitions[victim].count &&
             l->transitions[i].last_ts < l->transitions[victim].last_ts)) {
            victim = i;
        }
    }
    struct spiral_transition *tr = &l->transitions[victim];
    safe_copy(tr->from_id, sizeof(tr->from_id), from_id);
    safe_copy(tr->to_id, sizeof(tr->to_id), to_id);
    tr->count = 1;
    tr->last_ts = now;
}

static struct spiral_app_focus_stat *find_or_add_app_focus(struct spiral_learner *l,
                                                           const char *app_id,
                                                           time_t now) {
    if (!app_id || !app_id[0]) return NULL;
    for (size_t i = 0; i < l->app_focus_count; i++) {
        if (strcmp(l->app_focus[i].app_id, app_id) == 0) return &l->app_focus[i];
    }
    if (l->app_focus_count < SPIRAL_MAX_APP_FOCUS) {
        struct spiral_app_focus_stat *af = &l->app_focus[l->app_focus_count++];
        memset(af, 0, sizeof(*af));
        safe_copy(af->app_id, sizeof(af->app_id), app_id);
        af->last_ts = now;
        return af;
    }
    size_t victim = 0;
    for (size_t i = 1; i < l->app_focus_count; i++) {
        if (l->app_focus[i].last_ts < l->app_focus[victim].last_ts) victim = i;
    }
    struct spiral_app_focus_stat *af = &l->app_focus[victim];
    memset(af, 0, sizeof(*af));
    safe_copy(af->app_id, sizeof(af->app_id), app_id);
    af->last_ts = now;
    return af;
}

static double prior_for_kind(enum spiral_widget_kind kind, int hour) {
    bool morning = (hour >= 5 && hour < 12);
    bool work = (hour >= 9 && hour < 18);
    bool evening = (hour >= 18 && hour < 23);

    switch (kind) {
    case WIDGET_CLOCK: return morning ? 0.85 : 0.72;
    case WIDGET_TERMINAL: return work ? 0.82 : 0.58;
    case WIDGET_NOTES: return work ? 0.74 : 0.52;
    case WIDGET_SYSTEM: return 0.66;
    case WIDGET_WEB: return work ? 0.64 : 0.60;
    case WIDGET_AI: return 0.62;
    case WIDGET_NETWORK: return 0.50;
    case WIDGET_NOTIFICATIONS: return 0.48;
    case WIDGET_FILES: return work ? 0.52 : 0.38;
    case WIDGET_MEDIA: return evening ? 0.68 : 0.32;
    case WIDGET_WEATHER: return morning ? 0.70 : 0.36;
    case WIDGET_LAUNCHER: return 0.42;
    case WIDGET_SETTINGS: return 0.34;
    default: return 0.30;
    }
}

void spiral_learner_init(struct spiral_learner *l, const struct spiral_config *cfg) {
    memset(l, 0, sizeof(*l));
    l->count = cfg->widget_count;
    for (size_t i = 0; i < cfg->widget_count; i++) {
        safe_copy(l->stats[i].id, sizeof(l->stats[i].id), cfg->widgets[i].id);
        if (cfg->widgets[i].enabled) l->ordered_indices[l->ranked_count++] = (int)i;
    }
    safe_copy(l->last_insight, sizeof(l->last_insight),
              "Center = highest priority; spirals CCW");
}

static int find_stat_index(const struct spiral_learner *l, const char *id) {
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->stats[i].id, id) == 0) return (int)i;
    }
    return -1;
}

void spiral_learner_sync_widgets(struct spiral_learner *l, const struct spiral_config *cfg) {
    if (!l || !cfg) return;
    struct spiral_widget_stats old_stats[SPIRAL_MAX_WIDGETS];
    size_t old_count = l->count;
    memcpy(old_stats, l->stats, sizeof(old_stats));

    double old_boost[SPIRAL_MAX_WIDGETS];
    memcpy(old_boost, l->keyword_boost, sizeof(old_boost));

    memset(l->stats, 0, sizeof(l->stats));
    memset(l->keyword_boost, 0, sizeof(l->keyword_boost));
    l->count = cfg->widget_count;
    l->ranked_count = 0;

    for (size_t i = 0; i < cfg->widget_count; i++) {
        bool found = false;
        for (size_t j = 0; j < old_count; j++) {
            if (strcmp(old_stats[j].id, cfg->widgets[i].id) == 0) {
                l->stats[i] = old_stats[j];
                l->keyword_boost[i] = old_boost[j];
                found = true;
                break;
            }
        }
        if (!found) {
            safe_copy(l->stats[i].id, sizeof(l->stats[i].id), cfg->widgets[i].id);
        }
        if (cfg->widgets[i].enabled) {
            l->ordered_indices[l->ranked_count++] = (int)i;
        }
    }
}

bool spiral_learner_load(struct spiral_learner *l, const char *path) {
    return spiral_db_load(l, path);
}

bool spiral_learner_save(struct spiral_learner *l, const char *path) {
    return spiral_db_save(l, path);
}

void spiral_learner_record_click(struct spiral_learner *l, size_t widget_idx, time_t now) {
    if (widget_idx >= l->count) return;
    struct spiral_widget_stats *st = &l->stats[widget_idx];
    struct tm tm_now;
    localtime_r(&now, &tm_now);

    if (l->last_active_id[0]) {
        record_transition(l, l->last_active_id, st->id, now);
    }
    safe_copy(l->last_active_id, sizeof(l->last_active_id), st->id);

    st->clicks++;
    st->last_used = now;
    st->ema_interest = st->ema_interest * 0.85 + 1.0 * 0.15;
    st->hour_hist[tm_now.tm_hour] += 1.0;
    st->dow_hist[tm_now.tm_wday] += 1.0;
    l->total_interactions++;
    l->dirty = true;

    record_event(l, now, "click", st->id, "opened cell", 1.0);
}

void spiral_learner_record_dwell(struct spiral_learner *l, size_t widget_idx, double seconds, time_t now) {
    spiral_learner_record_app_dwell(l, (int)widget_idx, NULL, NULL, seconds, now);
}

void spiral_learner_record_app_dwell(struct spiral_learner *l, int widget_idx,
                                     const char *app_id, const char *win_title,
                                     double seconds, time_t now) {
    if (!l || seconds < 1.0) return;
    if (seconds > 3600.0) seconds = 3600.0;

    const char *wid = "";
    if (widget_idx >= 0 && (size_t)widget_idx < l->count) {
        struct spiral_widget_stats *st = &l->stats[widget_idx];
        st->total_dwell_sec += seconds;
        double norm = log1p(seconds) / log1p(600.0);
        st->ema_interest = st->ema_interest * 0.88 + norm * 0.12;
        wid = st->id;
    }

    if (app_id && app_id[0]) {
        struct spiral_app_focus_stat *af = find_or_add_app_focus(l, app_id, now);
        if (af) {
            af->dwell_sec += seconds;
            af->last_ts = now;
            if (win_title && win_title[0]) safe_copy(af->title, sizeof(af->title), win_title);
        }
    }

    l->dirty = true;
    char note[64];
    snprintf(note, sizeof(note), "%.0fs dwell", seconds);
    record_event_ext(l, now, "dwell", wid, note, seconds, app_id, win_title, 0);
}

void spiral_learner_record_focus(struct spiral_learner *l, int widget_idx,
                                 const char *app_id, const char *win_title, time_t now) {
    if (!l) return;
    if (app_id && app_id[0]) safe_copy(l->active_app_id, sizeof(l->active_app_id), app_id);
    if (win_title && win_title[0]) safe_copy(l->active_win_title, sizeof(l->active_win_title), win_title);

    struct spiral_app_focus_stat *af = find_or_add_app_focus(l, app_id, now);
    if (af) {
        af->switches++;
        af->last_ts = now;
        if (win_title && win_title[0]) safe_copy(af->title, sizeof(af->title), win_title);
    }

    const char *wid = (widget_idx >= 0 && (size_t)widget_idx < l->count) ? l->stats[widget_idx].id : "";
    if (wid[0]) {
        if (l->last_active_id[0]) record_transition(l, l->last_active_id, wid, now);
        safe_copy(l->last_active_id, sizeof(l->last_active_id), wid);
    }

    l->dirty = true;
    record_event_ext(l, now, "focus", wid,
                     (win_title && win_title[0]) ? win_title : "window focus",
                     1.0, app_id, win_title, 0);
}

void spiral_learner_record_idle(struct spiral_learner *l, bool started, int idle_sec, time_t now) {
    if (!l) return;
    if (idle_sec < 0) idle_sec = 0;
    l->is_idle = started;
    l->last_idle_sec = started ? idle_sec : 0;
    l->dirty = true;

    char note[64];
    if (started) snprintf(note, sizeof(note), "idle after %ds", idle_sec);
    else snprintf(note, sizeof(note), "resumed after %ds", idle_sec);
    record_event_ext(l, now, started ? "idle_start" : "idle_end", "system",
                     note, (double)idle_sec, l->active_app_id, l->active_win_title, idle_sec);
}

void spiral_learner_record_search_select(struct spiral_learner *l,
                                         const char *query, const char *kind,
                                         const char *target, const char *title,
                                         int widget_idx, time_t now) {
    if (!l || !kind || !kind[0] || !target || !target[0]) return;

    struct spiral_search_choice sc;
    memset(&sc, 0, sizeof(sc));
    sc.ts = now;
    safe_copy(sc.query, sizeof(sc.query), query);
    safe_copy(sc.kind, sizeof(sc.kind), kind);
    safe_copy(sc.target, sizeof(sc.target), target);
    safe_copy(sc.title, sizeof(sc.title), title);

    if (l->search_choice_count < SPIRAL_MAX_SEARCH_CHOICES) {
        memmove(l->search_choices + 1, l->search_choices,
                l->search_choice_count * sizeof(l->search_choices[0]));
        l->search_choice_count++;
    } else {
        memmove(l->search_choices + 1, l->search_choices,
                (SPIRAL_MAX_SEARCH_CHOICES - 1) * sizeof(l->search_choices[0]));
    }
    l->search_choices[0] = sc;

    if (l->pending_search_count < SPIRAL_MAX_PENDING_ROWS) {
        l->pending_searches[l->pending_search_count++] = sc;
    } else {
        memmove(l->pending_searches, l->pending_searches + 1,
                (SPIRAL_MAX_PENDING_ROWS - 1) * sizeof(l->pending_searches[0]));
        l->pending_searches[SPIRAL_MAX_PENDING_ROWS - 1] = sc;
    }

    const char *wid = (widget_idx >= 0 && (size_t)widget_idx < l->count) ? l->stats[widget_idx].id : kind;
    char note[SPIRAL_STR_MED];
    snprintf(note, sizeof(note), "%.48s -> %.80s", (query && query[0]) ? query : "(browse)", title ? title : target);
    l->dirty = true;
    record_event(l, now, "search_select", wid, note, 1.0);
}

int spiral_learner_search_boost(const struct spiral_learner *l,
                                const char *kind, const char *target) {
    if (!l || !kind || !target || !target[0]) return 0;
    int hits = 0;
    for (size_t i = 0; i < l->search_choice_count; i++) {
        if (strcmp(l->search_choices[i].kind, kind) == 0 &&
            strcmp(l->search_choices[i].target, target) == 0) {
            hits++;
        }
    }
    int boost = hits * 15;
    if (boost > 75) boost = 75;
    return boost;
}

void spiral_learner_toggle_pin(struct spiral_learner *l, size_t widget_idx, time_t now) {
    if (widget_idx >= l->count) return;
    struct spiral_widget_stats *st = &l->stats[widget_idx];
    st->pinned = (st->pinned == 1) ? 0 : 1;
    l->total_interactions++;
    l->dirty = true;
    record_event(l, now, st->pinned == 1 ? "pin" : "unpin", st->id, "user override", st->pinned);
}

void spiral_learner_demote(struct spiral_learner *l, size_t widget_idx, time_t now) {
    if (widget_idx >= l->count) return;
    struct spiral_widget_stats *st = &l->stats[widget_idx];
    st->dismisses++;
    st->pinned = (st->pinned == -1) ? 0 : -1;
    st->ema_interest *= 0.7;
    l->total_interactions++;
    l->dirty = true;
    record_event(l, now, "demote", st->id, "moved outward", -1.0);
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

void spiral_learner_apply_prompt(struct spiral_learner *l, const struct spiral_config *cfg,
                                 const char *prompt, time_t now) {
    if (!prompt || prompt[0] == '\0') return;
    safe_copy(l->last_prompt, sizeof(l->last_prompt), prompt);
    l->total_interactions++;
    l->dirty = true;

    for (size_t i = 0; i < l->count; i++) {
        l->keyword_boost[i] *= 0.35;
    }

    int matched = 0;
    for (size_t i = 0; i < cfg->widget_count && i < l->count; i++) {
        const struct spiral_widget_def *w = &cfg->widgets[i];
        bool hit = contains_ci(prompt, w->id) || contains_ci(prompt, w->title);

        if (!hit) {
            switch (w->kind) {
            case WIDGET_TERMINAL:
                hit = contains_ci(prompt, "code") || contains_ci(prompt, "shell") || contains_ci(prompt, "dev");
                break;
            case WIDGET_NOTES:
                hit = contains_ci(prompt, "task") || contains_ci(prompt, "todo") || contains_ci(prompt, "plan") || contains_ci(prompt, "focus");
                break;
            case WIDGET_MEDIA:
                hit = contains_ci(prompt, "music") || contains_ci(prompt, "song") || contains_ci(prompt, "relax") || contains_ci(prompt, "audio");
                break;
            case WIDGET_SYSTEM:
                hit = contains_ci(prompt, "cpu") || contains_ci(prompt, "ram") || contains_ci(prompt, "battery") || contains_ci(prompt, "perf");
                break;
            case WIDGET_WEB:
                hit = contains_ci(prompt, "browse") || contains_ci(prompt, "read") || contains_ci(prompt, "search") || contains_ci(prompt, "docs");
                break;
            case WIDGET_NETWORK:
                hit = contains_ci(prompt, "wifi") || contains_ci(prompt, "vpn") || contains_ci(prompt, "bluetooth") || contains_ci(prompt, "net");
                break;
            case WIDGET_WEATHER:
                hit = contains_ci(prompt, "rain") || contains_ci(prompt, "temp") || contains_ci(prompt, "outside") || contains_ci(prompt, "forecast");
                break;
            case WIDGET_CLOCK:
                hit = contains_ci(prompt, "time") || contains_ci(prompt, "schedule") || contains_ci(prompt, "meeting");
                break;
            case WIDGET_NOTIFICATIONS:
                hit = contains_ci(prompt, "notif") || contains_ci(prompt, "alert") || contains_ci(prompt, "message");
                break;
            case WIDGET_FILES:
                hit = contains_ci(prompt, "file") || contains_ci(prompt, "folder") || contains_ci(prompt, "download");
                break;
            default:
                break;
            }
        }

        if (hit) {
            l->keyword_boost[i] = 0.55;
            matched++;
        }
    }

    if (matched > 0) {
        snprintf(l->last_insight, sizeof(l->last_insight),
                 "Prioritized %d widget%s for \"%s\"",
                 matched, matched == 1 ? "" : "s", prompt);
    } else {
        snprintf(l->last_insight, sizeof(l->last_insight),
                 "Logged intent: \"%s\"", prompt);
    }
    record_event(l, now, "prompt", "ai", prompt, (double)matched);
}

void spiral_learner_apply_llm(struct spiral_learner *l, const struct spiral_config *cfg,
                              const char *ids[], const double scores[],
                              const char *hints[], size_t n,
                              const char *insight) {
    (void)cfg;
    for (size_t i = 0; i < n; i++) {
        int idx = find_stat_index(l, ids[i]);
        if (idx < 0) continue;
        double s = scores[i];
        if (s < 0.0) s = 0.0;
        if (s > 1.0) s = 1.0;
        l->stats[idx].llm_score = s;
        l->stats[idx].has_llm_score = true;
        if (hints && hints[i] && hints[i][0]) {
            safe_copy(l->stats[idx].llm_hint, sizeof(l->stats[idx].llm_hint), hints[i]);
        }
    }
    if (insight && insight[0]) {
        safe_copy(l->last_insight, sizeof(l->last_insight), insight);
    }
    l->dirty = true;
}

static const struct spiral_learner *g_sort_learner = NULL;

static int cmp_widget_rank(const void *a, const void *b) {
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    double sa = g_sort_learner->stats[ia].final_score;
    double sb = g_sort_learner->stats[ib].final_score;
    if (sa > sb) return -1;
    if (sa < sb) return 1;
    if (ia < ib) return -1;
    if (ia > ib) return 1;
    return 0;
}

bool spiral_learner_score(const struct spiral_learner *l, const struct spiral_config *cfg,
                          const struct spiral_widget_store *widgets, size_t idx,
                          time_t now, struct spiral_score *out) {
    if (!l || !cfg || !out || idx >= l->count || idx >= cfg->widget_count) return false;
    memset(out, 0, sizeof(*out));
    const struct spiral_widget_stats *st = &l->stats[idx];
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    int hour = tm_now.tm_hour;
    int wday = tm_now.tm_wday;

    double total_clicks = 1.0;
    for (size_t i = 0; i < l->count; i++) {
        total_clicks += (double)l->stats[i].clicks;
    }

    double trans_total_from_prev = 0.0;
    if (l->last_active_id[0]) {
        for (size_t t = 0; t < l->transition_count; t++) {
            if (strcmp(l->transitions[t].from_id, l->last_active_id) == 0) {
                trans_total_from_prev += (double)l->transitions[t].count;
            }
        }
    }

    double prior = prior_for_kind(cfg->widgets[idx].kind, hour);
    double urgency = widgets ? widgets->data[idx].urgency : 0.25;

    double hour_sum = 0.0;
    for (int h = 0; h < 24; h++) hour_sum += st->hour_hist[h];
    double tod_affinity = hour_sum > 0.0 ? (st->hour_hist[hour] / (hour_sum + 1.0)) : 0.0;

    double dow_sum = 0.0;
    for (int d = 0; d < 7; d++) dow_sum += st->dow_hist[d];
    double dow_affinity = dow_sum > 0.0 ? (st->dow_hist[wday] / (dow_sum + 1.0)) : 0.0;

    double trans_affinity = 0.0;
    if (trans_total_from_prev > 0.0 && l->last_active_id[0]) {
        for (size_t t = 0; t < l->transition_count; t++) {
            if (strcmp(l->transitions[t].from_id, l->last_active_id) == 0 &&
                strcmp(l->transitions[t].to_id, st->id) == 0) {
                trans_affinity = (double)l->transitions[t].count / (trans_total_from_prev + 1.0);
                break;
            }
        }
    }

    double recency = 0.0;
    if (st->last_used > 0 && now >= st->last_used) {
        double age_min = (double)(now - st->last_used) / 60.0;
        recency = exp(-age_min / 180.0);
    }

    double *part = out->part;
    part[SCORE_BASE] = 0.25 * prior;
    part[SCORE_CONDITIONS] = 0.22 * urgency;
    part[SCORE_HABIT] = 0.15 * st->ema_interest;
    part[SCORE_HOUR] = 0.10 * tod_affinity;
    part[SCORE_WEEKDAY] = 0.04 * dow_affinity;
    part[SCORE_SEQUENCE] = 0.08 * trans_affinity;
    part[SCORE_RECENCY] = 0.08 * recency;
    part[SCORE_DWELL] = 0.08 * (log1p(st->total_dwell_sec) / log1p(3600.0));
    part[SCORE_EXPLORE] = 0.06 * sqrt(log(total_clicks + 1.0) / (double)(st->clicks + 1));
    part[SCORE_PROMPT] = l->keyword_boost[idx];
    part[SCORE_DISMISS] = -fmin(0.35, 0.08 * log1p((double)st->dismisses));

    double raw = 0.0;
    for (int k = 0; k <= SCORE_DISMISS; k++) raw += part[k];
    double local = raw;
    if (local > 1.3) local = 1.3;
    if (local < 0.0) local = 0.0;
    /* Keep the parts adding up after the clamp. */
    if (local != raw) {
        for (int k = 0; k <= SCORE_DISMISS; k++) part[k] *= local / raw;
    }

    double blended = local;
    if (st->has_llm_score && cfg->llm.provider != LLM_PROVIDER_NONE) {
        double w = cfg->llm.blend_weight;
        blended = (1.0 - w) * local + w * st->llm_score;
        for (int k = 0; k <= SCORE_DISMISS; k++) part[k] *= 1.0 - w;
        part[SCORE_MODEL] = w * st->llm_score;
        out->model = st->llm_score;
        out->model_used = true;
    }

    if (st->pinned == 1) part[SCORE_PIN] = 1.0;
    else if (st->pinned == -1) part[SCORE_PIN] = -0.75;
    blended += part[SCORE_PIN];

    out->local = local;
    out->final = blended;
    out->urgency = urgency;
    out->sequence = trans_affinity;
    return true;
}

static const char *condition_phrase(enum spiral_widget_kind kind,
                                    const struct spiral_widget_store *widgets) {
    int battery = widgets ? widgets->sys.battery_pct : -1;
    switch (kind) {
    case WIDGET_SYSTEM:
        return battery >= 0 && battery <= 20 && !widgets->sys.battery_charging
                   ? "Battery is low" : "CPU or memory is busy";
    case WIDGET_NETWORK: return "The network is offline";
    case WIDGET_NOTIFICATIONS: return "Notifications are waiting";
    case WIDGET_NOTES: return "Tasks are waiting";
    case WIDGET_MEDIA: return "Something is playing";
    case WIDGET_CLOCK: return "It is early in the day";
    default: return "Needs attention now";
    }
}

size_t spiral_learner_explain(const struct spiral_score *score, const struct spiral_config *cfg,
                              const struct spiral_widget_store *widgets, size_t idx,
                              struct spiral_reason *out, size_t max) {
    if (!score || !cfg || !out || idx >= cfg->widget_count) return 0;
    struct spiral_reason all[SCORE_TERMS];
    size_t n = 0;
    double base = score->part[SCORE_BASE];
    /* Ordinary conditions are part of every tile's starting weight. */
    bool notable = score->urgency >= 0.5;
    if (!notable) base += score->part[SCORE_CONDITIONS];

    for (int k = 0; k < SCORE_TERMS; k++) {
        double v = k == SCORE_BASE ? base : score->part[k];
        const char *text = NULL;
        switch ((enum spiral_score_term)k) {
        case SCORE_BASE: text = "Default for this time of day"; break;
        case SCORE_CONDITIONS:
            if (notable) text = condition_phrase(cfg->widgets[idx].kind, widgets);
            break;
        case SCORE_HABIT: text = "You use it often lately"; break;
        case SCORE_HOUR: text = "Used often around this time"; break;
        case SCORE_WEEKDAY: text = "Used often on this weekday"; break;
        case SCORE_SEQUENCE: text = "Often follows your last one"; break;
        case SCORE_RECENCY: text = "You used it recently"; break;
        case SCORE_DWELL: text = "You spend time in it"; break;
        case SCORE_EXPLORE: text = "Not tried much yet"; break;
        case SCORE_PROMPT: text = "Matches your prompt"; break;
        case SCORE_DISMISS: text = "You dismissed it before"; break;
        case SCORE_MODEL:
            if (!score->model_used) break;
            if (score->model >= score->local) {
                text = "Suggested by the model";
            } else {
                /* Its effect is what blending took away from the local score. */
                v = cfg->llm.blend_weight * (score->model - score->local);
                text = "The model ranks it lower";
            }
            break;
        case SCORE_PIN: text = v > 0 ? "You pinned it" : "You moved it outward"; break;
        default: break;
        }
        if (!text || fabs(v) < 0.015) continue;
        struct spiral_reason r = {.term = (enum spiral_score_term)k, .value = v};
        safe_copy(r.text, sizeof(r.text), text);
        size_t at = n++;
        while (at > 0 && fabs(all[at - 1].value) < fabs(v)) {
            all[at] = all[at - 1];
            at--;
        }
        all[at] = r;
    }

    if (n > max) n = max;
    double total = 0.0;
    for (size_t i = 0; i < n; i++) total += fabs(all[i].value);
    for (size_t i = 0; i < n; i++) {
        out[i] = all[i];
        out[i].share = total > 0.0 ? fabs(all[i].value) / total : 0.0;
    }
    return n;
}

void spiral_learner_rank(struct spiral_learner *l,
                         const struct spiral_config *cfg,
                         const struct spiral_widget_store *widgets,
                         time_t now) {
    int count = 0;
    for (size_t i = 0; i < cfg->widget_count && i < l->count; i++) {
        if (!cfg->widgets[i].enabled) continue;
        struct spiral_widget_stats *st = &l->stats[i];
        struct spiral_score s;
        if (!spiral_learner_score(l, cfg, widgets, i, now, &s)) continue;
        st->local_score = s.local;

        const char *reason;
        if (st->pinned == 1) reason = "Pinned";
        else if (st->pinned == -1) reason = "Demoted";
        else if (s.urgency >= 0.75) reason = "Urgent";
        else if (l->keyword_boost[i] >= 0.2) reason = "Prompt match";
        else if (s.sequence >= 0.40) reason = "Follow-up";
        else if (s.model_used) reason = "Hybrid";
        else if (st->clicks > 0) reason = "Learned";
        else reason = "Time prior";
        safe_copy(st->reason, sizeof(st->reason), reason);

        st->final_score = s.final;
        l->ordered_indices[count++] = (int)i;
    }

    l->ranked_count = count;
    g_sort_learner = l;
    qsort(l->ordered_indices, (size_t)count, sizeof(int), cmp_widget_rank);
    g_sort_learner = NULL;
}

void spiral_learner_format_summary(const struct spiral_learner *l,
                                   const struct spiral_config *cfg,
                                   char *buf, size_t cap) {
    size_t pos = 0;
    /* Only aggregate activity keyed by widget ID leaves the local learner. */
    if (pos < cap) {
        pos += (size_t)snprintf(buf + pos, cap - pos, "widgets:\n");
    }
    for (size_t i = 0; i < l->count && i < cfg->widget_count && pos < cap; i++) {
        const struct spiral_widget_stats *st = &l->stats[i];
        pos += (size_t)snprintf(buf + pos, cap - pos,
                                "- %s: clicks=%d dwell=%.0fs dismiss=%d pin=%d local=%.2f\n",
                                st->id, st->clicks, st->total_dwell_sec, st->dismisses,
                                st->pinned, st->local_score);
    }

    if (l->transition_count > 0 && pos < cap) {
        pos += (size_t)snprintf(buf + pos, cap - pos, "transitions:\n");
        size_t show = l->transition_count < 6 ? l->transition_count : 6;
        for (size_t i = 0; i < show && pos < cap; i++) {
            const struct spiral_transition *tr = &l->transitions[i];
            pos += (size_t)snprintf(buf + pos, cap - pos,
                                    "- %s -> %s (%d)\n", tr->from_id, tr->to_id, tr->count);
        }
    }
}

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool make_auto_slug(const char *raw, char *out, size_t cap) {
    if (!raw || !out || cap < 8) return false;
    size_t pos = (size_t)snprintf(out, cap, "auto_");
    bool prev_sep = true;
    for (const char *p = raw; *p && pos + 1 < cap; p++) {
        unsigned char ch = (unsigned char)*p;
        if (isalnum(ch)) {
            out[pos++] = (char)tolower(ch);
            prev_sep = false;
        } else if (!prev_sep && pos + 1 < cap) {
            out[pos++] = '_';
            prev_sep = true;
        }
    }
    while (pos > 5 && out[pos - 1] == '_') pos--;
    out[pos] = '\0';
    return pos > 5;
}

void spiral_learner_ignore_auto(struct spiral_learner *l, const char *id_or_app) {
    if (!l || !id_or_app || !id_or_app[0]) return;
    for (size_t i = 0; i < l->auto_ignored_count; i++) {
        if (strcasecmp(l->auto_ignored[i], id_or_app) == 0) return;
    }
    if (l->auto_ignored_count < SPIRAL_MAX_AUTO_IGNORED) {
        safe_copy(l->auto_ignored[l->auto_ignored_count++], sizeof(l->auto_ignored[0]), id_or_app);
    } else {
        memmove(l->auto_ignored, l->auto_ignored + 1,
                (SPIRAL_MAX_AUTO_IGNORED - 1) * sizeof(l->auto_ignored[0]));
        safe_copy(l->auto_ignored[SPIRAL_MAX_AUTO_IGNORED - 1], sizeof(l->auto_ignored[0]), id_or_app);
    }
    l->dirty = true;
}

bool spiral_learner_is_auto_ignored(const struct spiral_learner *l, const char *id_or_app) {
    if (!l || !id_or_app || !id_or_app[0]) return false;
    for (size_t i = 0; i < l->auto_ignored_count; i++) {
        if (strcasecmp(l->auto_ignored[i], id_or_app) == 0) return true;
    }
    return false;
}

struct auto_app_cand {
    char id[SPIRAL_STR_SMALL];
    char title[SPIRAL_STR_SMALL];
    char icon_name[SPIRAL_STR_SMALL];
    char exec[SPIRAL_STR_LONG];
    char app_id[SPIRAL_STR_SMALL];
    int switches;
    int launches;
    double dwell_sec;
    time_t last_ts;
    double score;
};

static bool widget_matches_auto_cand(const struct spiral_widget_def *w,
                                     const struct auto_app_cand *c) {
    if (strcmp(w->id, c->id) == 0) return true;
    if (w->title[0] && strcasecmp(w->title, c->title) == 0) return true;
    if (w->app_cmd[0] && c->exec[0] && strcasecmp(w->app_cmd, c->exec) == 0) return true;
    if (w->app_id[0] && c->app_id[0]) {
        if (strcasecmp(w->app_id, c->app_id) == 0) return true;
        if (strlen(w->app_id) >= 4 && strlen(c->app_id) >= 4 &&
            (str_contains_ci(c->app_id, w->app_id) || str_contains_ci(w->app_id, c->app_id))) {
            return true;
        }
    }
    return false;
}

static struct auto_app_cand *find_or_add_auto_cand(struct auto_app_cand *cands,
                                                   size_t *count, size_t max_cands,
                                                   const char *id) {
    for (size_t i = 0; i < *count; i++) {
        if (strcmp(cands[i].id, id) == 0) return &cands[i];
    }
    if (*count >= max_cands) return NULL;
    struct auto_app_cand *c = &cands[(*count)++];
    memset(c, 0, sizeof(*c));
    safe_copy(c->id, sizeof(c->id), id);
    return c;
}

static int cmp_auto_cand(const void *a, const void *b) {
    const struct auto_app_cand *ca = a;
    const struct auto_app_cand *cb = b;
    if (cb->score > ca->score) return 1;
    if (cb->score < ca->score) return -1;
    if (cb->last_ts > ca->last_ts) return 1;
    if (cb->last_ts < ca->last_ts) return -1;
    return strcasecmp(ca->title, cb->title);
}

int spiral_learner_auto_add_apps(struct spiral_learner *l,
                               struct spiral_config *cfg,
                               const struct spiral_desktop_entry *desktops,
                               size_t desktop_count,
                               time_t now) {
    if (!l || !cfg || !cfg->auto_add_apps) return 0;

    int min_uses = cfg->auto_add_min_uses;
    if (min_uses < 1) min_uses = 1;
    if (min_uses > 20) min_uses = 20;

    size_t existing_auto = 0;
    for (size_t i = 0; i < cfg->widget_count; i++) {
        if (cfg->widgets[i].auto_added) existing_auto++;
    }
    if (existing_auto >= SPIRAL_MAX_AUTO_APPS || cfg->widget_count + 2 >= SPIRAL_MAX_WIDGETS) {
        return 0;
    }

    struct auto_app_cand cands[SPIRAL_MAX_APP_FOCUS + SPIRAL_MAX_SEARCH_CHOICES];
    size_t cand_count = 0;
    const size_t max_cands = sizeof(cands) / sizeof(cands[0]);

    /* 1. Aggregate Wayland window focus & dwell stats (matched to .desktop entries) */
    for (size_t i = 0; i < l->app_focus_count; i++) {
        const struct spiral_app_focus_stat *af = &l->app_focus[i];
        if (!af->app_id[0]) continue;
        if (strcasecmp(af->app_id, "spiral") == 0 ||
            strncasecmp(af->app_id, "spiral-settings", 15) == 0) {
            continue;
        }
        const struct spiral_desktop_entry *de = spiral_desktop_find_for_usage(
            desktops, desktop_count, af->app_id, NULL, af->title);
        if (!de || !de->exec[0] || !de->name[0]) continue;

        char slug[SPIRAL_STR_SMALL];
        const char *slug_src = de->desktop_id[0] ? de->desktop_id : de->name;
        if (!make_auto_slug(slug_src, slug, sizeof(slug))) continue;

        struct auto_app_cand *c = find_or_add_auto_cand(cands, &cand_count, max_cands, slug);
        if (!c) continue;
        if (!c->title[0]) safe_copy(c->title, sizeof(c->title), de->name);
        if (!c->icon_name[0]) safe_copy(c->icon_name, sizeof(c->icon_name), de->icon);
        if (!c->exec[0]) safe_copy(c->exec, sizeof(c->exec), de->exec);
        if (!c->app_id[0]) {
            safe_copy(c->app_id, sizeof(c->app_id),
                      de->wm_class[0] ? de->wm_class : af->app_id);
        }
        c->switches += af->switches;
        c->dwell_sec += af->dwell_sec;
        if (af->last_ts > c->last_ts) c->last_ts = af->last_ts;
    }

    /* 2. Aggregate app launches recorded from Apps launcher & Home '/' search */
    for (size_t i = 0; i < l->search_choice_count; i++) {
        const struct spiral_search_choice *sc = &l->search_choices[i];
        if (strcmp(sc->kind, "app") != 0 || !sc->target[0]) continue;
        const struct spiral_desktop_entry *de = spiral_desktop_find_for_usage(
            desktops, desktop_count, NULL, sc->target, sc->title);

        const char *title = NULL;
        const char *exec_cmd = NULL;
        const char *icon_name = "";
        const char *app_id = "";
        const char *slug_src = NULL;

        if (de && de->exec[0] && de->name[0]) {
            title = de->name;
            exec_cmd = de->exec;
            icon_name = de->icon;
            app_id = de->wm_class[0] ? de->wm_class : de->desktop_id;
            slug_src = de->desktop_id[0] ? de->desktop_id : de->name;
        } else if (sc->title[0] && strcmp(sc->title, sc->target) != 0) {
            title = sc->title;
            exec_cmd = sc->target;
            app_id = sc->title;
            slug_src = sc->title;
        } else {
            continue;
        }

        char slug[SPIRAL_STR_SMALL];
        if (!make_auto_slug(slug_src, slug, sizeof(slug))) continue;

        struct auto_app_cand *c = find_or_add_auto_cand(cands, &cand_count, max_cands, slug);
        if (!c) continue;
        if (!c->title[0]) safe_copy(c->title, sizeof(c->title), title);
        if (!c->icon_name[0]) safe_copy(c->icon_name, sizeof(c->icon_name), icon_name);
        if (!c->exec[0]) safe_copy(c->exec, sizeof(c->exec), exec_cmd);
        if (!c->app_id[0]) safe_copy(c->app_id, sizeof(c->app_id), app_id);
        c->launches++;
        if (sc->ts > c->last_ts) c->last_ts = sc->ts;
    }

    /* 3. Filter eligible candidates */
    struct auto_app_cand qualified[SPIRAL_MAX_APP_FOCUS + SPIRAL_MAX_SEARCH_CHOICES];
    size_t qual_count = 0;
    for (size_t i = 0; i < cand_count; i++) {
        struct auto_app_cand *c = &cands[i];
        if (strcmp(c->id, "auto_spiral") == 0 || strcmp(c->id, "auto_spiral_settings") == 0) {
            continue;
        }
        if (spiral_learner_is_auto_ignored(l, c->id) ||
            spiral_learner_is_auto_ignored(l, c->app_id)) {
            continue;
        }
        int uses = c->switches + c->launches;
        if (uses < min_uses && c->dwell_sec < (double)min_uses * 60.0) continue;

        bool exists = false;
        for (size_t w = 0; w < cfg->widget_count; w++) {
            if (widget_matches_auto_cand(&cfg->widgets[w], c)) {
                exists = true;
                break;
            }
        }
        if (exists) continue;

        c->score = (c->launches * 2.0 + c->switches) + (c->dwell_sec / 60.0);
        qualified[qual_count++] = *c;
    }

    if (qual_count == 0) return 0;
    if (qual_count > 1) {
        qsort(qualified, qual_count, sizeof(qualified[0]), cmp_auto_cand);
    }

    int added = 0;
    const char *added_ids[SPIRAL_MAX_AUTO_APPS];
    struct auto_app_cand added_meta[SPIRAL_MAX_AUTO_APPS];

    for (size_t i = 0; i < qual_count; i++) {
        if (existing_auto >= SPIRAL_MAX_AUTO_APPS ||
            cfg->widget_count + 2 >= SPIRAL_MAX_WIDGETS) {
            break;
        }
        const struct auto_app_cand *c = &qualified[i];
        if (!spiral_config_add_auto_widget(cfg, c->id, c->title, c->icon_name,
                                           c->exec, c->app_id)) {
            continue;
        }
        added_meta[added] = *c;
        added_ids[added] = added_meta[added].id;
        added++;
        existing_auto++;
    }

    if (added == 0) return 0;

    spiral_learner_sync_widgets(l, cfg);
    for (int a = 0; a < added; a++) {
        int idx = find_stat_index(l, added_ids[a]);
        if (idx >= 0) {
            struct spiral_widget_stats *st = &l->stats[idx];
            const struct auto_app_cand *c = &added_meta[a];
            st->clicks = c->launches + c->switches;
            st->total_dwell_sec = c->dwell_sec;
            st->last_used = c->last_ts > 0 ? c->last_ts : now;
            double ema = 0.25 + c->score * 0.05;
            if (ema > 0.85) ema = 0.85;
            st->ema_interest = ema;
            if (st->last_used > 0) {
                struct tm tm_last;
                localtime_r(&st->last_used, &tm_last);
                st->hour_hist[tm_last.tm_hour] += (double)(st->clicks > 0 ? st->clicks : 1);
                st->dow_hist[tm_last.tm_wday] += (double)(st->clicks > 0 ? st->clicks : 1);
            }
        }
        char note[SPIRAL_STR_MED];
        snprintf(note, sizeof(note), "auto-added %s", added_meta[a].title);
        record_event_ext(l, now, "auto_add", added_ids[a], note,
                         added_meta[a].score, added_meta[a].app_id, added_meta[a].title, 0);
    }
    l->dirty = true;
    return added;
}
