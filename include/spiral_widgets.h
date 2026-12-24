#ifndef SPIRAL_WIDGETS_H
#define SPIRAL_WIDGETS_H

#include "spiral_config.h"
#include "spiral_notify.h"
#include <stdbool.h>
#include <stdint.h>

#define SPIRAL_WIDGET_LINES 4

struct spiral_widget_snapshot {
    char headline[SPIRAL_STR_MED];
    char subline[SPIRAL_STR_MED];
    char detail[SPIRAL_WIDGET_LINES][SPIRAL_STR_MED];
    int detail_count;
    char badge[SPIRAL_STR_SMALL];
    double meter;         /* Optional 0..1 progress/gauge bar, negative if unused */
    double urgency;       /* 0.0..1.0 live context signal fed to learner */
    bool is_alert;
};

struct spiral_sys_metrics {
    double cpu_pct;
    double mem_pct;
    int mem_used_mb;
    int mem_total_mb;
    int battery_pct;      /* -1 if no battery */
    bool battery_charging;
    double load1;
    char net_name[32];
    char net_ip[48];
    bool net_up;
    bool bt_on;
    char media_status[16];
    char media_title[SPIRAL_STR_MED];
    char weather_summary[SPIRAL_STR_MED];
    char weather_temp[32];
    int note_count;
    uint64_t prev_cpu_total;
    uint64_t prev_cpu_idle;
    bool cpu_primed;
};

struct spiral_widget_store {
    struct spiral_sys_metrics sys;
    struct spiral_widget_snapshot data[SPIRAL_MAX_WIDGETS];
    char ai_insight[SPIRAL_STR_LONG];
    char ai_last_prompt[SPIRAL_STR_MED];
    char ai_status[SPIRAL_STR_MED];
    bool llm_online;
    struct spiral_notify_store *notifications; /* NULL outside the compositor */
};

void spiral_widgets_init(struct spiral_widget_store *store);
void spiral_widgets_refresh(struct spiral_widget_store *store,
                            const struct spiral_config *cfg,
                            const char *llm_hints[SPIRAL_MAX_WIDGETS],
                            int interaction_count);

/* Build a concise plain-text snapshot of current time & live context for the LLM. */
void spiral_widgets_format_context(const struct spiral_widget_store *store,
                                   char *buf, size_t cap);

#endif /* SPIRAL_WIDGETS_H */
