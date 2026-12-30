#ifndef SPIRAL_CONFIG_H
#define SPIRAL_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#define SPIRAL_MAX_WIDGETS 32
#define SPIRAL_STR_SMALL 64
#define SPIRAL_STR_MED 160
#define SPIRAL_STR_LONG 512

enum spiral_widget_kind {
    WIDGET_CLOCK = 0,
    WIDGET_SYSTEM,
    WIDGET_NOTES,
    WIDGET_TERMINAL,
    WIDGET_MEDIA,
    WIDGET_WEB,
    WIDGET_NETWORK,
    WIDGET_FILES,
    WIDGET_LAUNCHER,
    WIDGET_WEATHER,
    WIDGET_AI,
    WIDGET_SETTINGS,
    WIDGET_NOTIFICATIONS,
    WIDGET_CUSTOM
};

enum spiral_llm_provider {
    LLM_PROVIDER_NONE = 0,
    LLM_PROVIDER_OLLAMA,
    LLM_PROVIDER_OPENAI,
    LLM_PROVIDER_CODEX,
    LLM_PROVIDER_PI,
    LLM_PROVIDER_CLAUDE
};

#define SPIRAL_CLAUDE_DEFAULT_MODEL "haiku"

enum spiral_cell_shape {
    CELL_SHAPE_ROUNDED = 0,
    CELL_SHAPE_SQUARE,
    CELL_SHAPE_SQUIRCLE,
    CELL_SHAPE_CIRCLE,
    CELL_SHAPE_DIAMOND,
    CELL_SHAPE_HEXAGON,
    CELL_SHAPE_OCTAGON,
    CELL_SHAPE_COUNT
};

struct spiral_widget_def {
    char id[SPIRAL_STR_SMALL];
    char title[SPIRAL_STR_SMALL];
    char icon[16];
    char app_cmd[SPIRAL_STR_LONG];
    char app_id[SPIRAL_STR_SMALL]; /* Matching hint for focusing existing window */
    char accent_hex[16];
    enum spiral_widget_kind kind;
    char custom_cmd[SPIRAL_STR_LONG]; /* Optional shell command for WIDGET_CUSTOM */
    char icon_name[SPIRAL_STR_SMALL]; /* Optional .desktop Icon= name or path */
    bool auto_added;                  /* Added automatically from usage history */
    bool enabled;
};

struct spiral_llm_config {
    enum spiral_llm_provider provider;
    char endpoint[SPIRAL_STR_LONG];
    char model[SPIRAL_STR_MED];
    char codex_model[SPIRAL_STR_MED];
    char pi_model[SPIRAL_STR_MED];
    char claude_model[SPIRAL_STR_MED];
    char api_key[SPIRAL_STR_MED];
    int timeout_ms;
    int sync_interval_sec;
    double blend_weight; /* 0.0 = pure local learner, 1.0 = pure LLM rank */
};

struct spiral_theme {
    char bg_hex[16];
    char surface_hex[16];
    char surface_hover_hex[16];
    char border_hex[16];
    char accent_hex[16];
    char text_hex[16];
    char muted_hex[16];
    char ok_hex[16];
    char warn_hex[16];
    char wallpaper_path[SPIRAL_STR_LONG];
    enum spiral_cell_shape cell_shape;
    double opacity; /* 0.20..1.00 tile transparency */
    int blur;       /* 0..40 frosted blur radius in px */
};

enum spiral_accel_profile {
    ACCEL_PROFILE_DEFAULT = 0, /* device default */
    ACCEL_PROFILE_FLAT,
    ACCEL_PROFILE_ADAPTIVE,
    ACCEL_PROFILE_COUNT
};

#define SPIRAL_SCROLL_FACTOR_MIN 0.1
#define SPIRAL_SCROLL_FACTOR_MAX 10.0

/* Keyboard and pointer settings, named after Hyprland's input {} keys. Empty strings keep
 * the xkbcommon default (XKB_DEFAULT_* environment variables, then us/pc105). */
struct spiral_input_config {
    char kb_rules[SPIRAL_STR_SMALL];
    char kb_model[SPIRAL_STR_SMALL];
    char kb_layout[SPIRAL_STR_MED];
    char kb_variant[SPIRAL_STR_MED];
    char kb_options[SPIRAL_STR_MED];
    int repeat_rate;  /* Repeats per second [0..200]; 0 disables repeat */
    int repeat_delay; /* Milliseconds before repeating [100..2000] */
    double sensitivity; /* libinput accel speed [-1..1] */
    enum spiral_accel_profile accel_profile;
    bool natural_scroll; /* mice; touchpads use touchpad_natural_scroll */
    bool left_handed;
    double scroll_factor;
    bool touchpad_natural_scroll;
    bool tap_to_click;
    bool disable_while_typing;
    double touchpad_scroll_factor;
    bool clickfinger_behavior;
};

struct spiral_config {
    int max_cells;    /* Max visible cells on Home spiral (default 9, presets 9/25/49/81) */
    int cell_size;    /* 0 = auto, or fixed pixel side [48..512] */
    int cell_gap;     /* -1 = auto, or fixed gap [0..64] */
    double cell_shrink; /* Per-step spiral size reduction [0.00..0.10] */
    bool show_numbers; /* Opt-in 1..9 rank keycaps (default false) */
    bool vim_keys;     /* Opt-in vim motions h/j/k/l, 0/^/$, gg/G (default false) */
    bool save_notifications; /* Keep notification history across restarts (default true) */
    bool auto_add_apps; /* Automatically promote frequently used apps to Home */
    int auto_add_min_uses; /* Opens/focus switches (or minutes of dwell) before auto-adding [1..20] */
    double scale;       /* Output scale: 0 = auto, or [0.5..3.0] */
    int lock_after_min; /* Lock after this many idle minutes; 0 = never */
    int screen_off_min; /* Displays off after this many idle minutes; 0 = never */
    bool weather_fetch;
    char weather_location[SPIRAL_STR_SMALL];
    char state_path[SPIRAL_STR_LONG];
    char config_path[SPIRAL_STR_LONG];
    char events_path[SPIRAL_STR_LONG];
    char notes_path[SPIRAL_STR_LONG];
    char bookmarks_path[SPIRAL_STR_LONG];
    char weather_cache_path[SPIRAL_STR_LONG];
    char font_family[SPIRAL_STR_SMALL];
    struct spiral_input_config input;
    struct spiral_llm_config llm;
    struct spiral_theme theme;
    struct spiral_widget_def widgets[SPIRAL_MAX_WIDGETS];
    size_t widget_count;
};

void spiral_config_init_defaults(struct spiral_config *cfg);
bool spiral_config_load(struct spiral_config *cfg, const char *path_override);
bool spiral_config_save(const struct spiral_config *cfg, const char *path_override);
enum spiral_widget_kind spiral_widget_kind_from_str(const char *s);
const char *spiral_widget_kind_to_str(enum spiral_widget_kind kind);
enum spiral_llm_provider spiral_llm_provider_from_str(const char *s);
const char *spiral_llm_provider_to_str(enum spiral_llm_provider p);
enum spiral_cell_shape spiral_cell_shape_from_str(const char *s);
const char *spiral_cell_shape_to_str(enum spiral_cell_shape shape);
double spiral_normalize_scale(double scale);
int spiral_normalize_lock_after(int minutes);
int spiral_normalize_screen_off(int minutes);
/* Idle seconds before the displays turn off; 0 = never. About 30 s when locked. */
int spiral_screen_off_after(int screen_off_min, bool locked);
int spiral_normalize_repeat_rate(int rate);
int spiral_normalize_repeat_delay(int delay_ms);
double spiral_normalize_sensitivity(double v);
double spiral_normalize_scroll_factor(double v);
enum spiral_accel_profile spiral_accel_profile_from_str(const char *s);
const char *spiral_accel_profile_to_str(enum spiral_accel_profile p); /* "" for default */
bool spiral_is_valid_hex_color(const char *hex);
bool spiral_config_is_builtin_widget_id(const char *id);
bool spiral_config_add_custom_widget(struct spiral_config *cfg, char *out_id, size_t id_cap);
bool spiral_config_add_auto_widget(struct spiral_config *cfg,
                                   const char *id,
                                   const char *title,
                                   const char *icon_name,
                                   const char *app_cmd,
                                   const char *app_id);
bool spiral_config_remove_widget(struct spiral_config *cfg, size_t widget_idx);
void spiral_hex_to_rgba(const char *hex, double *r, double *g, double *b, double *a);
void spiral_expand_path(const char *path, char *out, size_t cap);
FILE *spiral_atomic_begin(const char *path, char *tmp, size_t cap);
bool spiral_atomic_commit(FILE *fp, const char *tmp, const char *path);
void spiral_ensure_parent_dir(const char *file_path);

#endif /* SPIRAL_CONFIG_H */
