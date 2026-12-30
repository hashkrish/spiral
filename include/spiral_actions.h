#ifndef SPIRAL_ACTIONS_H
#define SPIRAL_ACTIONS_H

/* Actions the model may propose and the user must confirm, and the two Home
 * sub-spirals ("Why here" and the confirmation). Everything from the model is
 * untrusted: it is only a proposal until validated against local state. */

#include "spiral_apps.h"
#include "spiral_config.h"
#include "spiral_ds.h"
#include "spiral_learner.h"
#include <stdint.h>

struct json_object;

#define SPIRAL_MAX_ACTIONS 3
#define SPIRAL_MAX_APP_CANDIDATES 8

#define SPIRAL_ACTIONS_INSTRUCTIONS \
    "Only if the user asks to open something or change a setting, you may also add " \
    "\"actions\", at most 3 of {\"type\":\"open_widget\",\"id\":\"...\"}, " \
    "{\"type\":\"open_app\",\"id\":\"...\"} or " \
    "{\"type\":\"set_setting\",\"key\":\"...\",\"value\":...}. " \
    "Use only ids and keys listed in the message, with the value's JSON type. " \
    "The user confirms each action before it runs."

enum spiral_action_type {
    SPIRAL_ACTION_OPEN_WIDGET = 0,
    SPIRAL_ACTION_OPEN_APP,
    SPIRAL_ACTION_SET_SETTING
};

enum spiral_value_kind { AVAL_NONE = 0, AVAL_BOOL, AVAL_NUMBER_INT, AVAL_NUMBER, AVAL_STRING };

/* A well-typed proposal, not yet checked against this machine. */
struct spiral_action_proposal {
    enum spiral_action_type type;
    char target[SPIRAL_STR_SMALL]; /* id or setting key */
    enum spiral_value_kind value_kind;
    bool boolean;
    double number;
    char string[16];
};

/* A validated action. label is generated here from local data only. */
struct spiral_action {
    struct spiral_action_proposal proposal;
    int widget_idx;              /* open_widget */
    int field;                   /* set_setting: enum spiral_setting_field */
    char value[24];              /* set_setting: text for the Settings editor */
    char exec[SPIRAL_STR_LONG];  /* open_app: Exec= of the installed entry */
    char label[SPIRAL_STR_LONG]; /* What confirming will do */
};

size_t spiral_actions_parse(struct json_object *array, struct spiral_action_proposal *out,
                            size_t max);
bool spiral_actions_validate(const struct spiral_config *cfg,
                             const struct spiral_desktop_entry *apps, size_t app_count,
                             const struct spiral_action_proposal *proposal,
                             struct spiral_action *out);
/* Valid, distinct actions in proposal order. */
size_t spiral_actions_validate_all(const struct spiral_config *cfg,
                                   const struct spiral_desktop_entry *apps, size_t app_count,
                                   const struct spiral_action_proposal *proposals, size_t count,
                                   struct spiral_action out[SPIRAL_MAX_ACTIONS]);

/* The part of a user prompt that tells the model what it may propose. */
void spiral_actions_prompt_context(const struct spiral_config *cfg,
                                   const struct spiral_desktop_entry *apps, size_t app_count,
                                   const char *prompt, char *buf, size_t cap);
/* Drop control characters (and bytes that would split a line). */
void spiral_actions_clean_text(char *dst, size_t cap, const char *src);

void spiral_why_build_screen(const struct spiral_config *cfg, int widget_idx,
                             int rank, int ranked_count,
                             const struct spiral_reason *reasons, size_t reason_count,
                             struct spiral_screen_spec *out);
/* summary must stay valid while the screen is drawn. */
void spiral_actions_build_screen(const struct spiral_action *actions, size_t count,
                                 const char *summary, struct spiral_screen_spec *out);

#endif /* SPIRAL_ACTIONS_H */
