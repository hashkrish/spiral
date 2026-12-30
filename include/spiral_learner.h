#ifndef SPIRAL_LEARNER_H
#define SPIRAL_LEARNER_H

#include "spiral_apps.h"
#include "spiral_config.h"
#include "spiral_widgets.h"
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define SPIRAL_MAX_EVENTS         32
#define SPIRAL_MAX_TRANSITIONS    64
#define SPIRAL_MAX_APP_FOCUS      64
#define SPIRAL_MAX_SEARCH_CHOICES 64
#define SPIRAL_MAX_PENDING_ROWS   128
#define SPIRAL_MAX_AUTO_APPS      12
#define SPIRAL_MAX_AUTO_IGNORED   32
#define SPIRAL_IDLE_THRESHOLD_SEC 120

struct spiral_widget_stats {
    char id[SPIRAL_STR_SMALL];
    int clicks;
    double total_dwell_sec;
    int dismisses;
    int pinned;           /* 0 = normal, 1 = pinned boost, -1 = demoted */
    double ema_interest;  /* Recency-weighted interaction score */
    double hour_hist[24]; /* Smoothed usage by hour of day */
    double dow_hist[7];   /* Smoothed usage by day of week */
    time_t last_used;

    /* Computed live scores */
    double local_score;
    double llm_score;     /* 0..1 from LLM if available */
    bool has_llm_score;
    double final_score;
    char llm_hint[SPIRAL_STR_MED];
    char reason[SPIRAL_STR_MED];
};

struct spiral_event {
    time_t ts;
    char kind[24];        /* click, dwell, pin, unpin, demote, prompt, search_select, focus, idle_start, idle_end */
    char widget_id[SPIRAL_STR_SMALL];
    char note[SPIRAL_STR_MED];
    double value;
    char app_id[SPIRAL_STR_SMALL];
    char win_title[SPIRAL_STR_MED];
    int idle_sec;
};

struct spiral_transition {
    char from_id[SPIRAL_STR_SMALL];
    char to_id[SPIRAL_STR_SMALL];
    int count;
    time_t last_ts;
};

struct spiral_app_focus_stat {
    char app_id[SPIRAL_STR_SMALL];
    char title[SPIRAL_STR_MED];
    int switches;
    double dwell_sec;
    time_t last_ts;
};

struct spiral_search_choice {
    time_t ts;
    char query[SPIRAL_STR_MED];
    char kind[24];        /* widget, app, setting, note, bookmark, file */
    char target[SPIRAL_STR_LONG];
    char title[SPIRAL_STR_SMALL];
};

struct spiral_learner {
    struct spiral_widget_stats stats[SPIRAL_MAX_WIDGETS];
    size_t count;
    int total_interactions;
    struct spiral_event events[SPIRAL_MAX_EVENTS];
    size_t event_head;
    size_t event_count;
    struct spiral_event pending_events[SPIRAL_MAX_PENDING_ROWS];
    size_t pending_event_count;

    struct spiral_transition transitions[SPIRAL_MAX_TRANSITIONS];
    size_t transition_count;
    char last_active_id[SPIRAL_STR_SMALL];

    struct spiral_app_focus_stat app_focus[SPIRAL_MAX_APP_FOCUS];
    size_t app_focus_count;
    char active_app_id[SPIRAL_STR_SMALL];
    char active_win_title[SPIRAL_STR_MED];

    struct spiral_search_choice search_choices[SPIRAL_MAX_SEARCH_CHOICES];
    size_t search_choice_count;
    struct spiral_search_choice pending_searches[SPIRAL_MAX_PENDING_ROWS];
    size_t pending_search_count;

    int last_idle_sec;
    bool is_idle;

    char auto_ignored[SPIRAL_MAX_AUTO_IGNORED][SPIRAL_STR_SMALL];
    size_t auto_ignored_count;

    int ranked_count; /* Enabled widgets only */
    int ordered_indices[SPIRAL_MAX_WIDGETS]; /* Sorted highest priority -> lowest */
    char last_insight[SPIRAL_STR_LONG];
    char last_prompt[SPIRAL_STR_MED];
    double keyword_boost[SPIRAL_MAX_WIDGETS]; /* Temporary boosts from user prompt */
    bool dirty;
};

void spiral_learner_init(struct spiral_learner *l, const struct spiral_config *cfg);
void spiral_learner_sync_widgets(struct spiral_learner *l, const struct spiral_config *cfg);
bool spiral_learner_load(struct spiral_learner *l, const char *path);
bool spiral_learner_save(struct spiral_learner *l, const char *path);

void spiral_learner_record_click(struct spiral_learner *l, size_t widget_idx, time_t now);
void spiral_learner_record_dwell(struct spiral_learner *l, size_t widget_idx, double seconds, time_t now);
void spiral_learner_record_app_dwell(struct spiral_learner *l, int widget_idx,
                                     const char *app_id, const char *win_title,
                                     double seconds, time_t now);
void spiral_learner_record_focus(struct spiral_learner *l, int widget_idx,
                                 const char *app_id, const char *win_title, time_t now);
void spiral_learner_record_idle(struct spiral_learner *l, bool started, int idle_sec, time_t now);
void spiral_learner_record_search_select(struct spiral_learner *l,
                                         const char *query, const char *kind,
                                         const char *target, const char *title,
                                         int widget_idx, time_t now);
int spiral_learner_search_boost(const struct spiral_learner *l,
                                const char *kind, const char *target);

void spiral_learner_ignore_auto(struct spiral_learner *l, const char *id_or_app);
bool spiral_learner_is_auto_ignored(const struct spiral_learner *l, const char *id_or_app);
int spiral_learner_auto_add_apps(struct spiral_learner *l,
                               struct spiral_config *cfg,
                               const struct spiral_desktop_entry *desktops,
                               size_t desktop_count,
                               time_t now);

void spiral_learner_toggle_pin(struct spiral_learner *l, size_t widget_idx, time_t now);
void spiral_learner_demote(struct spiral_learner *l, size_t widget_idx, time_t now);
void spiral_learner_apply_prompt(struct spiral_learner *l, const struct spiral_config *cfg,
                                 const char *prompt, time_t now);
void spiral_learner_apply_llm(struct spiral_learner *l, const struct spiral_config *cfg,
                              const char *ids[], const double scores[],
                              const char *hints[], size_t n,
                              const char *insight);

/* Every term of a widget's score. spiral_learner_rank() ranks by the value
 * spiral_learner_score() returns, so an explanation cannot drift from the order. */
enum spiral_score_term {
    SCORE_BASE = 0, SCORE_CONDITIONS, SCORE_HABIT, SCORE_HOUR, SCORE_WEEKDAY,
    SCORE_SEQUENCE, SCORE_RECENCY, SCORE_DWELL, SCORE_EXPLORE, SCORE_PROMPT,
    SCORE_DISMISS, SCORE_MODEL, SCORE_PIN, SCORE_TERMS
};

struct spiral_score {
    double part[SCORE_TERMS]; /* Contributions; they add up to final */
    double local;             /* Clamped local score */
    double final;
    double urgency;
    double sequence;          /* Share of follow-ups from the last widget */
    double model;             /* Model score, when model_used */
    bool model_used;
};

#define SPIRAL_MAX_REASONS 7
struct spiral_reason {
    enum spiral_score_term term;
    double value; /* Signed contribution */
    double share; /* 0..1 of all listed reasons */
    char text[64];
};

bool spiral_learner_score(const struct spiral_learner *l, const struct spiral_config *cfg,
                          const struct spiral_widget_store *widgets, size_t idx,
                          time_t now, struct spiral_score *out);
/* Meaningful reasons as short phrases, strongest first. */
size_t spiral_learner_explain(const struct spiral_score *score, const struct spiral_config *cfg,
                              const struct spiral_widget_store *widgets, size_t idx,
                              struct spiral_reason *out, size_t max);

/* Recompute scores & ordered_indices (0 = center highest priority). */
void spiral_learner_rank(struct spiral_learner *l,
                         const struct spiral_config *cfg,
                         const struct spiral_widget_store *widgets,
                         time_t now);

/* Format recent interaction events, transitions, active app & stats summary for the LLM. */
void spiral_learner_format_summary(const struct spiral_learner *l,
                                   const struct spiral_config *cfg,
                                   char *buf, size_t cap);

#endif /* SPIRAL_LEARNER_H */
