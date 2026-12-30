#include "spiral_actions.h"
#include "spiral_settings.h"

#include <ctype.h>
#include <json-c/json.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* The only settings the model may change. None of them runs a command, moves
 * data off the machine or weakens locking. */
static const struct {
    const char *key;
    const char *label;
    enum spiral_setting_field field;
    enum spiral_value_kind kind;
    const char *range;
} settings[] = {
    {"max_cells", "Max cells", SET_GEN_MAX_CELLS, AVAL_NUMBER_INT, "integer 1-81"},
    {"cell_size", "Cell size", SET_GEN_CELL_SIZE, AVAL_NUMBER_INT, "integer, 0 = auto, or 48-512"},
    {"cell_gap", "Cell gap", SET_GEN_CELL_GAP, AVAL_NUMBER_INT, "integer, -1 = auto, or 0-64"},
    {"cell_shrink", "Cell shrink", SET_GEN_CELL_SHRINK, AVAL_NUMBER, "number 0-0.1"},
    {"show_numbers", "Number keycaps", SET_GEN_SHOW_NUMBERS, AVAL_BOOL, "boolean"},
    {"vim_keys", "Vim keys", SET_GEN_VIM_KEYS, AVAL_BOOL, "boolean"},
    {"scale", "Display scale", SET_GEN_SCALE, AVAL_NUMBER, "number, 0 = auto, or 0.5-3"},
    {"cell_shape", "Cell shape", SET_THEME_CELL_SHAPE, AVAL_STRING,
     "rounded|square|squircle|circle|diamond|hexagon|octagon"},
    {"opacity", "Tile opacity", SET_THEME_OPACITY, AVAL_NUMBER, "number 0.2-1"},
    {"blur", "Wallpaper blur", SET_THEME_BLUR, AVAL_NUMBER_INT, "integer 0-40"},
    {"accent", "Accent color", SET_THEME_ACCENT, AVAL_STRING, "#RRGGBB"},
};
#define SETTING_COUNT (sizeof(settings) / sizeof(settings[0]))

void spiral_actions_clean_text(char *dst, size_t cap, const char *src) {
    if (!dst || !cap) return;
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && n + 1 < cap; p++) {
        /* C1 controls and the bidi/line separators could rearrange a label. */
        if (*p == 0xc2 && p[1] >= 0x80 && p[1] <= 0x9f) { p++; continue; }
        if (*p == 0xe2 && p[1] == 0x80 && p[2] >= 0x8b && p[2] <= 0xaf &&
            (p[2] <= 0x8f || p[2] >= 0xa8)) { p += 2; continue; }
        if (*p == 0xe2 && p[1] == 0x81 && p[2] >= 0xa6 && p[2] <= 0xa9) { p += 2; continue; }
        dst[n++] = (*p < 0x20 || *p == 0x7f) ? ' ' : (char)*p;
    }
    dst[n] = '\0';
}

/* A JSON string that fits and is printable ASCII, as ids and keys are. */
static bool copy_token(struct json_object *j, char *out, size_t cap) {
    if (!j || !json_object_is_type(j, json_type_string)) return false;
    const char *s = json_object_get_string(j);
    size_t len = (size_t)json_object_get_string_len(j);
    if (!len || len >= cap || strlen(s) != len) return false;
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)s[i] < 0x20 || (unsigned char)s[i] == 0x7f) return false;
    }
    memcpy(out, s, len + 1);
    return true;
}

static bool parse_one(struct json_object *item, struct spiral_action_proposal *p) {
    memset(p, 0, sizeof(*p));
    if (!item || !json_object_is_type(item, json_type_object)) return false;
    struct json_object *jtype = NULL, *jtarget = NULL, *jvalue = NULL;
    char type[16];
    if (!json_object_object_get_ex(item, "type", &jtype) ||
        !copy_token(jtype, type, sizeof(type))) return false;
    const char *field = "id";
    if (!strcmp(type, "open_widget")) p->type = SPIRAL_ACTION_OPEN_WIDGET;
    else if (!strcmp(type, "open_app")) p->type = SPIRAL_ACTION_OPEN_APP;
    else if (!strcmp(type, "set_setting")) {
        p->type = SPIRAL_ACTION_SET_SETTING;
        field = "key";
    } else return false;
    if (!json_object_object_get_ex(item, field, &jtarget) ||
        !copy_token(jtarget, p->target, sizeof(p->target))) return false;

    /* No extra members: a proposal carrying a command or path is not trusted. */
    int members = json_object_object_length(item);
    if (p->type != SPIRAL_ACTION_SET_SETTING) return members == 2;
    if (members != 3 || !json_object_object_get_ex(item, "value", &jvalue) || !jvalue)
        return false;

    switch (json_object_get_type(jvalue)) {
    case json_type_boolean:
        p->value_kind = AVAL_BOOL;
        p->boolean = json_object_get_boolean(jvalue);
        return true;
    case json_type_int:
    case json_type_double:
        p->value_kind = json_object_is_type(jvalue, json_type_int) ? AVAL_NUMBER_INT : AVAL_NUMBER;
        p->number = json_object_get_double(jvalue);
        return isfinite(p->number) && fabs(p->number) <= 100000.0;
    case json_type_string:
        p->value_kind = AVAL_STRING;
        return copy_token(jvalue, p->string, sizeof(p->string));
    default:
        return false;
    }
}

size_t spiral_actions_parse(struct json_object *array, struct spiral_action_proposal *out,
                            size_t max) {
    if (!array || !out || !json_object_is_type(array, json_type_array)) return 0;
    size_t len = json_object_array_length(array), n = 0;
    /* Look no further than a few entries, so a huge array costs nothing. */
    if (len > 16) len = 16;
    for (size_t i = 0; i < len && n < max; i++) {
        if (parse_one(json_object_array_get_idx(array, i), &out[n])) n++;
    }
    return n;
}

/* Widgets that start a program when activated, rather than opening a view. */
static bool launches_command(const struct spiral_widget_def *w) {
    return w->kind != WIDGET_AI && w->kind != WIDGET_SETTINGS &&
           spiral_app_kind_for_widget(w->kind) == SPIRAL_APP_NONE && w->app_cmd[0];
}

/* A command for a label, marked when it does not fit. */
static void show_command(char *dst, size_t cap, const char *cmd) {
    spiral_actions_clean_text(dst, cap, cmd);
    if (strlen(cmd) < cap) return;
    size_t end = cap - 4;
    while (end && ((unsigned char)dst[end] & 0xc0) == 0x80) end--;
    memcpy(dst + end, "\xe2\x80\xa6", 4);
}

static bool edit_text(const struct spiral_action_proposal *p, size_t row, char *out, size_t cap) {
    enum spiral_value_kind kind = settings[row].kind;
    if (kind == AVAL_BOOL) {
        if (p->value_kind != AVAL_BOOL) return false;
        snprintf(out, cap, "%s", p->boolean ? "true" : "false");
    } else if (kind == AVAL_NUMBER_INT) {
        if (p->value_kind != AVAL_NUMBER_INT) return false;
        snprintf(out, cap, "%.0f", p->number);
    } else if (kind == AVAL_NUMBER) {
        if (p->value_kind != AVAL_NUMBER_INT && p->value_kind != AVAL_NUMBER) return false;
        snprintf(out, cap, "%.4f", p->number);
    } else {
        if (p->value_kind != AVAL_STRING) return false;
        if (settings[row].field == SET_THEME_CELL_SHAPE) {
            enum spiral_cell_shape sh = spiral_cell_shape_from_str(p->string);
            if (strcmp(spiral_cell_shape_to_str(sh), p->string)) return false;
        } else if (p->string[0] != '#' || !spiral_is_valid_hex_color(p->string)) {
            return false;
        }
        snprintf(out, cap, "%s", p->string);
    }
    return true;
}

/* Run the value through the Settings editor on a scratch copy, so the label
 * shows what clamping will really store. */
static bool validate_setting(const struct spiral_config *cfg,
                             const struct spiral_action_proposal *p, struct spiral_action *out) {
    size_t row = 0;
    while (row < SETTING_COUNT && strcmp(settings[row].key, p->target)) row++;
    if (row == SETTING_COUNT || !edit_text(p, row, out->value, sizeof(out->value))) return false;
    out->field = settings[row].field;

    struct spiral_config *next = malloc(sizeof(*next));
    struct spiral_settings *s = calloc(1, sizeof(*s));
    bool ok = false;
    if (next && s) {
        *next = *cfg;
        spiral_settings_init(s, next);
        s->auto_save = false;
        size_t i = 0;
        while (i < s->item_count && (int)s->items[i].field != out->field) i++;
        if (i < s->item_count) {
            struct spiral_setting_item item = s->items[i];
            char before[SPIRAL_STR_LONG], after[SPIRAL_STR_LONG];
            spiral_settings_format_value(&item, cfg, false, before, sizeof(before));
            s->editing = true;
            s->edit_item_idx = (int)i;
            snprintf(s->edit_buf, sizeof(s->edit_buf), "%s", out->value);
            if (spiral_settings_commit_edit(s, next) != SETTINGS_CHG_NONE) {
                spiral_settings_format_value(&item, next, false, after, sizeof(after));
                if (strcmp(before, after)) {
                    snprintf(out->label, sizeof(out->label), "Set %s to %.40s (now %.40s)",
                             settings[row].label, after, before);
                    ok = true;
                }
            }
        }
    }
    free(s);
    free(next);
    return ok;
}

bool spiral_actions_validate(const struct spiral_config *cfg,
                             const struct spiral_desktop_entry *apps, size_t app_count,
                             const struct spiral_action_proposal *p, struct spiral_action *out) {
    if (!cfg || !p || !out) return false;
    memset(out, 0, sizeof(*out));
    out->proposal = *p;
    out->widget_idx = -1;
    char name[SPIRAL_STR_SMALL], cmd[160];

    if (p->type == SPIRAL_ACTION_SET_SETTING) return validate_setting(cfg, p, out);
    if (p->type == SPIRAL_ACTION_OPEN_WIDGET) {
        for (size_t i = 0; i < cfg->widget_count; i++) {
            const struct spiral_widget_def *w = &cfg->widgets[i];
            if (!w->enabled || strcmp(w->id, p->target)) continue;
            out->widget_idx = (int)i;
            spiral_actions_clean_text(name, sizeof(name), w->title);
            if (launches_command(w)) {
                show_command(cmd, sizeof(cmd), w->app_cmd);
                snprintf(out->label, sizeof(out->label), "Open %s (runs: %s)", name, cmd);
            } else {
                snprintf(out->label, sizeof(out->label), "Open %s", name);
            }
            return true;
        }
        return false;
    }
    if (p->type != SPIRAL_ACTION_OPEN_APP || !apps) return false;
    for (size_t i = 0; i < app_count; i++) {
        if (strcmp(apps[i].desktop_id, p->target) || !apps[i].exec[0]) continue;
        snprintf(out->exec, sizeof(out->exec), "%s", apps[i].exec);
        spiral_actions_clean_text(name, sizeof(name), apps[i].name);
        show_command(cmd, sizeof(cmd), apps[i].exec);
        snprintf(out->label, sizeof(out->label), "Launch %s (runs: %s)", name, cmd);
        return true;
    }
    return false;
}

size_t spiral_actions_validate_all(const struct spiral_config *cfg,
                                   const struct spiral_desktop_entry *apps, size_t app_count,
                                   const struct spiral_action_proposal *proposals, size_t count,
                                   struct spiral_action out[SPIRAL_MAX_ACTIONS]) {
    size_t n = 0;
    for (size_t i = 0; i < count && n < SPIRAL_MAX_ACTIONS; i++) {
        if (!spiral_actions_validate(cfg, apps, app_count, &proposals[i], &out[n])) continue;
        bool dup = false;
        for (size_t j = 0; j < n; j++) {
            dup |= out[j].proposal.type == proposals[i].type &&
                   !strcmp(out[j].proposal.target, proposals[i].target);
        }
        if (!dup) n++;
    }
    return n;
}

static bool word_prefix_match(const char *name, const char *word, size_t len) {
    for (const char *p = name; *p; p++) {
        if (p != name && isalnum((unsigned char)p[-1])) continue;
        if (!strncasecmp(p, word, len)) return true;
    }
    return false;
}

static bool app_matches_prompt(const char *name, const char *prompt) {
    static const char *const skip[] = {
        "the", "and", "for", "with", "open", "launch", "start", "run", "app", "please",
        "set", "show", "make", "turn", "use", "can", "you", "want", "need", "some",
        "all", "more", "off", "this", "that", "settings",
    };
    for (const char *p = prompt; *p;) {
        while (*p && !isalnum((unsigned char)*p)) p++;
        const char *start = p;
        while (isalnum((unsigned char)*p)) p++;
        size_t len = (size_t)(p - start);
        if (len < 3) continue;
        bool common = false;
        for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); i++) {
            common |= strlen(skip[i]) == len && !strncasecmp(skip[i], start, len);
        }
        if (!common && word_prefix_match(name, start, len)) return true;
    }
    return false;
}

static void append(char *buf, size_t cap, const char *a, const char *b, const char *c) {
    size_t used = strlen(buf);
    size_t need = strlen(a) + strlen(b) + strlen(c);
    if (used + need < cap) snprintf(buf + used, cap - used, "%s%s%s", a, b, c);
}

void spiral_actions_prompt_context(const struct spiral_config *cfg,
                                   const struct spiral_desktop_entry *apps, size_t app_count,
                                   const char *prompt, char *buf, size_t cap) {
    if (!buf || !cap) return;
    buf[0] = '\0';
    if (!cfg || !prompt) return;
    struct spiral_settings *s = calloc(1, sizeof(*s));
    if (s) {
        spiral_settings_init(s, cfg);
        append(buf, cap, "settings (key=current; allowed values):\n", "", "");
        for (size_t row = 0; row < SETTING_COUNT; row++) {
            for (size_t i = 0; i < s->item_count; i++) {
                if (s->items[i].field != settings[row].field) continue;
                char value[SPIRAL_STR_LONG], line[128];
                spiral_settings_format_value(&s->items[i], cfg, false, value, sizeof(value));
                snprintf(line, sizeof(line), "- %s=%.24s; %s\n", settings[row].key, value,
                         settings[row].range);
                append(buf, cap, line, "", "");
                break;
            }
        }
        free(s);
    }
    append(buf, cap, "widget ids:", "", "");
    for (size_t i = 0; i < cfg->widget_count; i++) {
        if (cfg->widgets[i].enabled) append(buf, cap, " ", cfg->widgets[i].id, "");
    }
    append(buf, cap, "\n", "", "");

    size_t found = 0;
    for (size_t i = 0; apps && i < app_count && found < SPIRAL_MAX_APP_CANDIDATES; i++) {
        if (!app_matches_prompt(apps[i].name, prompt)) continue;
        char id[SPIRAL_STR_SMALL], name[SPIRAL_STR_SMALL], line[160];
        spiral_actions_clean_text(id, sizeof(id), apps[i].desktop_id);
        spiral_actions_clean_text(name, sizeof(name), apps[i].name);
        snprintf(line, sizeof(line), "- %s (%s)\n", id, name);
        if (!found++) append(buf, cap, "installed apps matching the prompt, id (name):\n", "", "");
        append(buf, cap, line, "", "");
    }
}

static void tile(struct spiral_screen_spec *out, enum spiral_ds_icon icon, const char *title,
                 double meter) {
    struct spiral_tile_spec *t = &out->tiles[out->tile_count++];
    t->icon = icon;
    spiral_actions_clean_text(t->title, sizeof(t->title), title);
    t->meter = meter;
    t->wrap_title = true;
}

void spiral_why_build_screen(const struct spiral_config *cfg, int widget_idx,
                             int rank, int ranked_count,
                             const struct spiral_reason *reasons, size_t reason_count,
                             struct spiral_screen_spec *out) {
    memset(out, 0, sizeof(*out));
    if (widget_idx < 0 || (size_t)widget_idx >= cfg->widget_count) return;
    const struct spiral_widget_def *w = &cfg->widgets[widget_idx];
    tile(out, spiral_ds_icon_for_widget(w->kind), w->title, -1.0);
    out->tiles[0].wrap_title = false;
    snprintf(out->tiles[0].subline, sizeof(out->tiles[0].subline), "Rank %d of %d",
             rank + 1, ranked_count);
    for (size_t i = 0; i < reason_count && out->tile_count < SPIRAL_MAX_CELLS; i++) {
        bool against = reasons[i].value < 0;
        enum spiral_ds_icon icon = reasons[i].term == SCORE_MODEL ? DS_ICON_AI :
                                   reasons[i].term == SCORE_HOUR ||
                                   reasons[i].term == SCORE_RECENCY ? DS_ICON_CLOCK :
                                   against ? DS_ICON_VOL_DOWN : DS_ICON_CHECK;
        tile(out, icon, reasons[i].text, reasons[i].share);
        out->tiles[out->tile_count - 1].is_danger = against;
    }
}

void spiral_actions_build_screen(const struct spiral_action *actions, size_t count,
                                 const char *summary, struct spiral_screen_spec *out) {
    memset(out, 0, sizeof(*out));
    tile(out, DS_ICON_AI, "Spiral AI", -1.0);
    for (size_t i = 0; i < count && i < SPIRAL_MAX_ACTIONS; i++) {
        enum spiral_ds_icon icon =
            actions[i].proposal.type == SPIRAL_ACTION_SET_SETTING ? DS_ICON_SETTINGS :
            actions[i].proposal.type == SPIRAL_ACTION_OPEN_APP ? DS_ICON_LAUNCHER : DS_ICON_PLAY;
        struct spiral_tile_spec *t = &out->tiles[out->tile_count++];
        t->icon = icon;
        t->meter = -1.0;
        t->wrap_title = true;
        t->long_title = actions[i].label;
    }
    tile(out, DS_ICON_CLOSE, "Cancel", -1.0);
    out->has_center_input = true;
    out->center_input.icon = DS_ICON_AI;
    out->center_input.read_only = true;
    snprintf(out->center_input.heading, sizeof(out->center_input.heading), "Spiral AI");
    out->center_input.text = summary;
    snprintf(out->center_input.hint, sizeof(out->center_input.hint), "Pick one · Esc cancel");
}
