#ifndef SPIRAL_DS_H
#define SPIRAL_DS_H

#include "spiral_config.h"
#include "spiral_layout.h"
#include <stdbool.h>

/* Shared Spiral Design System geometry & visual tokens.
 * Every built-in Spiral app derives its layout and surface styling from these values. */
#define SPIRAL_DS_RADIUS_MAX        24.0
#define SPIRAL_DS_RADIUS_RATIO      0.092
#define SPIRAL_DS_PAD_RATIO         0.105
#define SPIRAL_DS_FOCUS_OFFSET_MAX  4.0
#define SPIRAL_DS_FOCUS_GAP_RATIO   0.35
#define SPIRAL_DS_FOCUS_STROKE      2.0
#define SPIRAL_DS_BORDER_STROKE     1.0
#define SPIRAL_DS_ICON_MAX          46.0
#define SPIRAL_DS_ICON_TINY_RATIO   0.36
#define SPIRAL_DS_ICON_COMPACT_RATIO 0.21
#define SPIRAL_DS_ICON_FULL_RATIO   0.16
#define SPIRAL_DS_KEYCAP_MIN        16.0
#define SPIRAL_DS_KEYCAP_MAX        30.0
#define SPIRAL_DS_KEYCAP_RATIO      0.12
#define SPIRAL_DS_COMPACT_PX        140.0
#define SPIRAL_DS_TINY_PX           76.0
#define SPIRAL_DS_SUBLINE_MIN_PX    96.0
#define SPIRAL_DS_STATUS_MIN_PX     86.0
#define SPIRAL_DS_GLOW_ALPHA        0.085
#define SPIRAL_DS_GLOW_MUTED_ALPHA  0.04
#define SPIRAL_DS_DOT_RADIUS        3.6
#define SPIRAL_DS_BRIGHTNESS_CUTOFF 0.54

/* Complete vector icon registry shared by all Spiral apps. */
enum spiral_ds_icon {
    DS_ICON_CLOCK = 0,
    DS_ICON_SYSTEM,
    DS_ICON_NOTES,
    DS_ICON_TERMINAL,
    DS_ICON_MEDIA,
    DS_ICON_WEB,
    DS_ICON_NETWORK,
    DS_ICON_FILES,
    DS_ICON_LAUNCHER,
    DS_ICON_WEATHER,
    DS_ICON_AI,
    DS_ICON_SETTINGS,
    DS_ICON_CUSTOM,
    DS_ICON_SEARCH,
    DS_ICON_PLUS,
    DS_ICON_CHECK,
    DS_ICON_BACK,
    DS_ICON_REFRESH,
    DS_ICON_RESIZE,
    DS_ICON_PALETTE,
    DS_ICON_CLOSE,
    DS_ICON_PLAY,
    DS_ICON_PAUSE,
    DS_ICON_NEXT,
    DS_ICON_PREV,
    DS_ICON_VOL_UP,
    DS_ICON_VOL_DOWN,
    DS_ICON_MUTE,
    DS_ICON_FILE,
    DS_ICON_UP_DIR,
    DS_ICON_BELL,
    DS_ICON_LOCK,
    DS_ICON_SUSPEND,
    DS_ICON_POWER,
    DS_ICON_MOUSE
};

/* Pure data spec for one tile inside any Spiral screen. */
struct spiral_tile_spec {
    enum spiral_ds_icon icon;
    char title[SPIRAL_STR_SMALL];
    char subline[SPIRAL_STR_MED];
    char accent_hex[16];     /* Empty = theme.accent_hex */
    double title_scale;      /* 0.0 = default ratio */
    double meter;            /* Optional 0..1 bar inside tile; <0 if unused */
    bool has_dot;
    bool dot_ok;             /* true = ok_hex, false = warn_hex */
    int pinned;              /* 0 = none, 1 = pin, -1 = demoted arrow */
    bool is_color;           /* Render rounded color swatch instead of icon */
    bool is_path;            /* Ellipsize subline from start so filename stays visible */
    bool is_alert;           /* Tint icon & border with warn_hex */
    bool is_danger;          /* Destructive action tile (warn_hex) */
    bool muted;              /* Lower visual emphasis (disabled / read-only) */
    bool wrap_title;         /* Show the whole title over several lines; no subline */
    const char *long_title;  /* Replaces title when wrapping; outlives the screen */
    char thumb_path[SPIRAL_STR_LONG]; /* Optional image/video path for cover-fit thumbnail */
    char icon_path[SPIRAL_STR_LONG];  /* Optional app icon (PNG/SVG/XPM) drawn aspect-preserved */
    char preview_text[192];           /* Optional opening text snippet for readable files */
};

/* Pure data spec for center-cell (rank 0) search, prompt, or inline editor. */
struct spiral_center_spec {
    enum spiral_ds_icon icon;
    char heading[SPIRAL_STR_SMALL];
    const char *text;
    const char *placeholder;
    char hint[SPIRAL_STR_MED];
    const char *swatch_hex;  /* Optional live color swatch preview */
    bool hint_is_error;
    bool read_only;
};

/* Pure data model for any complete Spiral screen. */
struct spiral_screen_spec {
    struct spiral_tile_spec tiles[SPIRAL_MAX_CELLS];
    int tile_count;
    int selected_rank;
    bool active_is_keyboard;
    bool has_center_input;
    struct spiral_center_spec center_input;
};

static inline enum spiral_ds_icon spiral_ds_icon_for_widget(enum spiral_widget_kind kind) {
    switch (kind) {
    case WIDGET_CLOCK:    return DS_ICON_CLOCK;
    case WIDGET_SYSTEM:   return DS_ICON_SYSTEM;
    case WIDGET_NOTES:    return DS_ICON_NOTES;
    case WIDGET_TERMINAL: return DS_ICON_TERMINAL;
    case WIDGET_MEDIA:    return DS_ICON_MEDIA;
    case WIDGET_WEB:      return DS_ICON_WEB;
    case WIDGET_NETWORK:  return DS_ICON_NETWORK;
    case WIDGET_FILES:    return DS_ICON_FILES;
    case WIDGET_LAUNCHER: return DS_ICON_LAUNCHER;
    case WIDGET_WEATHER:  return DS_ICON_WEATHER;
    case WIDGET_AI:       return DS_ICON_AI;
    case WIDGET_SETTINGS: return DS_ICON_SETTINGS;
    case WIDGET_NOTIFICATIONS: return DS_ICON_BELL;
    default:              return DS_ICON_CUSTOM;
    }
}

#endif /* SPIRAL_DS_H */
