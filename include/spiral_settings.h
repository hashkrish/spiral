#ifndef SPIRAL_SETTINGS_H
#define SPIRAL_SETTINGS_H

#include "spiral_config.h"
#include "spiral_ds.h"
#include "spiral_layout.h"
#include <stdbool.h>
#include <stddef.h>

#define SPIRAL_MAX_SETTINGS 384

enum spiral_settings_view {
    SVIEW_ROOT = 0,
    SVIEW_GENERAL,
    SVIEW_LLM,
    SVIEW_THEME,
    SVIEW_WIDGETS,
    SVIEW_WIDGET_DETAIL,
    SVIEW_INPUT
};

enum spiral_setting_type {
    SETTING_BOOL = 0,
    SETTING_INT,
    SETTING_DOUBLE,
    SETTING_ENUM,
    SETTING_STRING,
    SETTING_COLOR,
    SETTING_ACTION
};

enum spiral_setting_field {
    SET_GEN_MAX_CELLS = 0,
    SET_GEN_CELL_SIZE,
    SET_GEN_CELL_GAP,
    SET_GEN_CELL_SHRINK,
    SET_GEN_SHOW_NUMBERS,
    SET_GEN_VIM_KEYS,
    SET_GEN_AUTO_ADD_APPS,
    SET_GEN_AUTO_ADD_MIN_USES,
    SET_GEN_SAVE_NOTIFICATIONS,
    SET_GEN_FONT_FAMILY,
    SET_GEN_WEATHER_FETCH,
    SET_GEN_WEATHER_LOCATION,
    SET_GEN_NOTES_PATH,
    SET_GEN_BOOKMARKS_PATH,
    SET_GEN_STATE_PATH,
    SET_GEN_EVENTS_PATH,
    SET_GEN_WEATHER_CACHE_PATH,
    SET_GEN_CONFIG_PATH,
    SET_GEN_SCALE,
    SET_GEN_LOCK_AFTER,
    SET_GEN_SCREEN_OFF,

    SET_LLM_PROVIDER,
    SET_LLM_ENDPOINT,
    SET_LLM_MODEL,
    SET_LLM_API_KEY,
    SET_LLM_TIMEOUT_MS,
    SET_LLM_SYNC_INTERVAL,
    SET_LLM_BLEND_WEIGHT,
    SET_LLM_SYNC_NOW,

    SET_THEME_BG,
    SET_THEME_SURFACE,
    SET_THEME_SURFACE_HOVER,
    SET_THEME_BORDER,
    SET_THEME_ACCENT,
    SET_THEME_TEXT,
    SET_THEME_MUTED,
    SET_THEME_OK,
    SET_THEME_WARN,
    SET_THEME_WALLPAPER,
    SET_THEME_CELL_SHAPE,
    SET_THEME_OPACITY,
    SET_THEME_BLUR,
    SET_THEME_RESET,

    SET_ACT_ADD_WIDGET,
    SET_ACT_RESET_ALL,
    SET_ACT_SAVE,

    SET_WIDGET_ENABLED,
    SET_WIDGET_TITLE,
    SET_WIDGET_ICON,
    SET_WIDGET_KIND,
    SET_WIDGET_APP_CMD,
    SET_WIDGET_APP_ID,
    SET_WIDGET_ACCENT,
    SET_WIDGET_CUSTOM_CMD,
    SET_WIDGET_REMOVE,

    SET_INPUT_SENSITIVITY,
    SET_INPUT_ACCEL_PROFILE,
    SET_INPUT_NATURAL_SCROLL,
    SET_INPUT_LEFT_HANDED,
    SET_INPUT_SCROLL_FACTOR,
    SET_INPUT_TOUCHPAD_NATURAL_SCROLL,
    SET_INPUT_TAP_TO_CLICK,
    SET_INPUT_DWT,
    SET_INPUT_TOUCHPAD_SCROLL_FACTOR,
    SET_INPUT_CLICKFINGER
};

enum spiral_settings_change {
    SETTINGS_CHG_NONE     = 0,
    SETTINGS_CHG_CONFIG   = 1 << 0,
    SETTINGS_CHG_LLM      = 1 << 1,
    SETTINGS_CHG_WIDGETS  = 1 << 2,
    SETTINGS_CHG_SYNC_NOW = 1 << 3,
    SETTINGS_CHG_CLOSE          = 1 << 4,
    SETTINGS_CHG_SAVED          = 1 << 5,
    SETTINGS_CHG_PICK_WALLPAPER = 1 << 6
};

enum spiral_settings_cell_kind {
    SCELL_HUB = 0,
    SCELL_SETTING,
    SCELL_CATEGORY,
    SCELL_WIDGET,
    SCELL_ACTION
};

enum spiral_settings_action {
    SACT_SAVE = 0,
    SACT_ADD_WIDGET,
    SACT_RESET_ALL,
    SACT_BACK,
    SACT_HOME
};

struct spiral_setting_item {
    enum spiral_settings_view view;
    enum spiral_setting_type type;
    enum spiral_setting_field field;
    int widget_idx; /* -1 for global settings */
    bool readonly;
    bool secret;
    double min_val;
    double max_val;
    double step;
    char section[SPIRAL_STR_SMALL + 16];
    char key[SPIRAL_STR_SMALL];
    char label[SPIRAL_STR_SMALL];
    char description[SPIRAL_STR_MED];
};

struct spiral_settings_cell {
    enum spiral_settings_cell_kind kind;
    int value; /* item_idx, view enum, widget_idx, or action enum */
    int widget_kind; /* enum spiral_widget_kind, or -1 for special icon */
    char title[SPIRAL_STR_SMALL];
    char subline[SPIRAL_STR_MED];
    char accent_hex[16];
    bool has_dot;
    bool dot_ok;
    bool is_color;
    bool is_path;
    bool muted_tile;
    bool is_danger;
};

struct spiral_settings {
    struct spiral_setting_item items[SPIRAL_MAX_SETTINGS];
    size_t item_count;

    struct spiral_settings_cell cells[SPIRAL_MAX_CELLS];
    int cell_count; /* Always >= 1 (cells[0] is the center hub) */
    size_t match_count; /* Exact match count when searching */

    enum spiral_settings_view view;
    int selected_widget_idx;
    int selected_rank;
    bool pointer_on_cell;
    bool active_is_keyboard;

    bool search_active;
    char search_query[SPIRAL_STR_MED];
    size_t search_len;

    bool editing;
    int edit_item_idx; /* index into items[] */
    char edit_buf[SPIRAL_STR_LONG];
    size_t edit_len;

    bool dirty;
    bool auto_save;
    char removed_widget_id[SPIRAL_STR_SMALL];
    char status_msg[SPIRAL_STR_LONG + 16];
    bool status_is_error;

    struct spiral_layout layout;
};

const char *spiral_settings_view_name(enum spiral_settings_view view);

void spiral_settings_init(struct spiral_settings *s, const struct spiral_config *cfg);
void spiral_settings_rebuild(struct spiral_settings *s, const struct spiral_config *cfg);
void spiral_settings_compute_layout(struct spiral_settings *s, const struct spiral_config *cfg,
                                    int width, int height);

void spiral_settings_format_value(const struct spiral_setting_item *item,
                                  const struct spiral_config *cfg,
                                  bool mask_secret,
                                  char *out, size_t cap);

void spiral_settings_set_view(struct spiral_settings *s,
                              const struct spiral_config *cfg,
                              enum spiral_settings_view view,
                              int widget_idx);
void spiral_settings_set_search(struct spiral_settings *s,
                                const struct spiral_config *cfg,
                                const char *query);
void spiral_settings_clear_search(struct spiral_settings *s,
                                  const struct spiral_config *cfg);
void spiral_settings_begin_search(struct spiral_settings *s);
void spiral_settings_search_append(struct spiral_settings *s,
                                   const struct spiral_config *cfg,
                                   const char *utf8);
void spiral_settings_search_backspace(struct spiral_settings *s,
                                      const struct spiral_config *cfg);

/* Returns bitmask of enum spiral_settings_change. */
unsigned spiral_settings_back(struct spiral_settings *s, const struct spiral_config *cfg);
unsigned spiral_settings_activate_rank(struct spiral_settings *s,
                                       struct spiral_config *cfg,
                                       int rank);
unsigned spiral_settings_step_rank(struct spiral_settings *s,
                                   struct spiral_config *cfg,
                                   int rank,
                                   int dir);
unsigned spiral_settings_begin_edit(struct spiral_settings *s,
                                    const struct spiral_config *cfg,
                                    int item_idx);
unsigned spiral_settings_step_edit(struct spiral_settings *s,
                                   const struct spiral_config *cfg,
                                   int dir);
unsigned spiral_settings_commit_edit(struct spiral_settings *s,
                                     struct spiral_config *cfg);
void spiral_settings_cancel_edit(struct spiral_settings *s);
void spiral_settings_edit_append(struct spiral_settings *s, const char *utf8);
void spiral_settings_edit_backspace(struct spiral_settings *s);

unsigned spiral_settings_save(struct spiral_settings *s, const struct spiral_config *cfg);
unsigned spiral_settings_reset_all(struct spiral_settings *s, struct spiral_config *cfg);

/* Build a canonical Spiral Design System screen spec for spiral_ui_render_screen(). */
void spiral_settings_build_screen(const struct spiral_settings *s,
                                  const struct spiral_config *cfg,
                                  struct spiral_screen_spec *out);

/* Return item index in items[] for a spiral rank, or -1 if not a setting cell. */
int spiral_settings_item_at_rank(const struct spiral_settings *s, int rank);

/* Return the rank displaying item_idx, or -1 if not currently visible. */
int spiral_settings_rank_for_item(const struct spiral_settings *s, int item_idx);

#endif /* SPIRAL_SETTINGS_H */
