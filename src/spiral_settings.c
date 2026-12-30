#include "spiral_settings.h"
#include "spiral_llm.h"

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

static void set_status(struct spiral_settings *s, const char *msg, bool is_error) {
    safe_copy(s->status_msg, sizeof(s->status_msg), msg);
    s->status_is_error = is_error;
}

static void utf8_pop(char *buf, size_t *len) {
    if (!buf || !len || *len == 0) return;
    do {
        (*len)--;
    } while (*len > 0 && ((unsigned char)buf[*len] & 0xc0) == 0x80);
    buf[*len] = '\0';
}

static bool contains_ci_range(const char *hay, const char *needle, size_t nlen) {
    if (!hay || !needle || nlen == 0) return false;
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

static const char *short_cell_size(int size, char *buf, size_t cap) {
    if (size <= 0) {
        snprintf(buf, cap, "Auto");
    } else {
        snprintf(buf, cap, "%d px", size);
    }
    return buf;
}

const char *spiral_settings_view_name(enum spiral_settings_view view) {
    switch (view) {
    case SVIEW_ROOT:          return "Settings";
    case SVIEW_GENERAL:       return "General";
    case SVIEW_LLM:           return "LLM & AI";
    case SVIEW_THEME:         return "Theme";
    case SVIEW_WIDGETS:       return "Widgets";
    case SVIEW_WIDGET_DETAIL: return "Widget";
    case SVIEW_INPUT:         return "Input";
    default:                  return "Settings";
    }
}

static struct spiral_setting_item *push_item(struct spiral_settings *s,
                                             enum spiral_settings_view view,
                                             const char *section,
                                             const char *key,
                                             const char *label,
                                             const char *desc,
                                             enum spiral_setting_type type,
                                             enum spiral_setting_field field,
                                             int widget_idx) {
    if (!s || s->item_count >= SPIRAL_MAX_SETTINGS) return NULL;
    struct spiral_setting_item *it = &s->items[s->item_count++];
    memset(it, 0, sizeof(*it));
    it->view = view;
    it->type = type;
    it->field = field;
    it->widget_idx = widget_idx;
    safe_copy(it->section, sizeof(it->section), section);
    safe_copy(it->key, sizeof(it->key), key);
    safe_copy(it->label, sizeof(it->label), label);
    safe_copy(it->description, sizeof(it->description), desc);
    return it;
}

static void build_items(struct spiral_settings *s, const struct spiral_config *cfg) {
    s->item_count = 0;
    struct spiral_setting_item *it;

    /* General (16 settings) */
    it = push_item(s, SVIEW_GENERAL, "General", "max_cells", "Max cells",
                   "Max visible cells on Home spiral (9, 25, 49, 81)", SETTING_INT, SET_GEN_MAX_CELLS, -1);
    if (it) { it->min_val = 1; it->max_val = SPIRAL_MAX_CELLS; it->step = 16; }

    it = push_item(s, SVIEW_GENERAL, "General", "cell_size", "Cell size",
                   "Auto or fixed px (96, 128, 160, 192, 224, 256, 320)", SETTING_INT, SET_GEN_CELL_SIZE, -1);
    if (it) { it->min_val = 0; it->max_val = SPIRAL_CELL_SIZE_MAX; it->step = 32; }

    it = push_item(s, SVIEW_GENERAL, "General", "cell_gap", "Gap",
                   "Auto or fixed px spacing between cells (0-64)", SETTING_INT, SET_GEN_CELL_GAP, -1);
    if (it) { it->min_val = -1; it->max_val = SPIRAL_CELL_GAP_MAX; it->step = 2; }

    it = push_item(s, SVIEW_GENERAL, "General", "cell_shrink", "Cell shrink",
                   "Progressive spiral size reduction (0.00-0.10)", SETTING_DOUBLE, SET_GEN_CELL_SHRINK, -1);
    if (it) { it->min_val = 0.0; it->max_val = SPIRAL_CELL_SHRINK_MAX; it->step = 0.01; }

    push_item(s, SVIEW_GENERAL, "General", "show_numbers", "Numbers",
              "Show 1-9 spiral rank keycaps on tiles", SETTING_BOOL, SET_GEN_SHOW_NUMBERS, -1);

    push_item(s, SVIEW_GENERAL, "General", "vim_keys", "Vim keys",
              "Move with h/j/k/l, 0/^/$ and gg/G", SETTING_BOOL, SET_GEN_VIM_KEYS, -1);

    push_item(s, SVIEW_GENERAL, "General", "save_notifications", "History",
              "Keep notifications across restarts; off deletes them", SETTING_BOOL, SET_GEN_SAVE_NOTIFICATIONS, -1);

    push_item(s, SVIEW_GENERAL, "General", "auto_add_apps", "Auto-add",
              "Add frequently used apps to Home automatically", SETTING_BOOL, SET_GEN_AUTO_ADD_APPS, -1);

    it = push_item(s, SVIEW_GENERAL, "General", "auto_add_min_uses", "Add after",
                   "Opens/switches (or minutes) before auto-adding (1-20)", SETTING_INT, SET_GEN_AUTO_ADD_MIN_USES, -1);
    if (it) { it->min_val = 1; it->max_val = 20; it->step = 1; }

    it = push_item(s, SVIEW_GENERAL, "General", "scale", "Scale",
                   "Display scale: Auto or 0.50-3.00", SETTING_DOUBLE, SET_GEN_SCALE, -1);
    if (it) { it->min_val = 0.0; it->max_val = 3.0; it->step = 0.25; }

    it = push_item(s, SVIEW_GENERAL, "General", "lock_after_min", "Lock after",
                   "Idle minutes before the screen locks (0 = never)", SETTING_INT, SET_GEN_LOCK_AFTER, -1);
    if (it) { it->min_val = 0; it->max_val = 240; it->step = 5; }

    it = push_item(s, SVIEW_GENERAL, "General", "screen_off_min", "Screen off",
                   "Idle minutes before displays turn off (0 = never)", SETTING_INT, SET_GEN_SCREEN_OFF, -1);
    if (it) { it->min_val = 0; it->max_val = 240; it->step = 5; }

    push_item(s, SVIEW_GENERAL, "General", "font_family", "Font",
              "Comma-separated font stack used by Pango", SETTING_STRING, SET_GEN_FONT_FAMILY, -1);

    push_item(s, SVIEW_GENERAL, "General", "weather_fetch", "Weather fetch",
              "Get weather for Location from wttr.in every 30 minutes", SETTING_BOOL, SET_GEN_WEATHER_FETCH, -1);

    push_item(s, SVIEW_GENERAL, "General", "weather_location", "Location",
              "City or place name used by the Weather widget", SETTING_STRING, SET_GEN_WEATHER_LOCATION, -1);

    push_item(s, SVIEW_GENERAL, "General", "notes_path", "Notes path",
              "Path to tasks file previewed by Notes widget", SETTING_STRING, SET_GEN_NOTES_PATH, -1);

    push_item(s, SVIEW_GENERAL, "General", "bookmarks_path", "Bookmarks",
              "Path to bookmarks file counted by Web widget", SETTING_STRING, SET_GEN_BOOKMARKS_PATH, -1);

    push_item(s, SVIEW_GENERAL, "General", "state_path", "State DB",
              "SQLite3 DB (stats, events, transitions, search, focus)", SETTING_STRING, SET_GEN_STATE_PATH, -1);

    push_item(s, SVIEW_GENERAL, "General", "events_path", "Events log",
              "Legacy path (events are stored in State DB)", SETTING_STRING, SET_GEN_EVENTS_PATH, -1);

    push_item(s, SVIEW_GENERAL, "General", "weather_cache_path", "Weather",
              "Weather cache file read by the Weather widget", SETTING_STRING, SET_GEN_WEATHER_CACHE_PATH, -1);

    it = push_item(s, SVIEW_GENERAL, "General", "config_path", "Config file",
                   "Active spiral.conf path (read-only)", SETTING_STRING, SET_GEN_CONFIG_PATH, -1);
    if (it) it->readonly = true;

    /* LLM & AI (8 settings -> 9-cell spiral with center hub!) */
    push_item(s, SVIEW_LLM, "LLM & AI", "provider", "Provider",
              "Ranking backend: none, Ollama, OpenAI-compatible, Codex, Pi, or Claude Code", SETTING_ENUM, SET_LLM_PROVIDER, -1);

    push_item(s, SVIEW_LLM, "LLM & AI", "endpoint", "Endpoint",
              "Chat completions URL for Ollama or OpenAI server", SETTING_STRING, SET_LLM_ENDPOINT, -1);

    push_item(s, SVIEW_LLM, "LLM & AI", "model", "Model",
              "Model identifier for the LLM endpoint or CLI provider", SETTING_STRING, SET_LLM_MODEL, -1);

    it = push_item(s, SVIEW_LLM, "LLM & AI", "api_key", "API key",
                   "Optional Bearer token for authenticated endpoints", SETTING_STRING, SET_LLM_API_KEY, -1);
    if (it) it->secret = true;

    it = push_item(s, SVIEW_LLM, "LLM & AI", "timeout_ms", "Timeout",
                   "Request timeout in ms (CLI providers use at least 30000)", SETTING_INT, SET_LLM_TIMEOUT_MS, -1);
    if (it) { it->min_val = 200; it->max_val = 60000; it->step = 250; }

    it = push_item(s, SVIEW_LLM, "LLM & AI", "sync_interval_sec", "Sync interval",
                   "Seconds between auto LLM refreshes (0 = manual)", SETTING_INT, SET_LLM_SYNC_INTERVAL, -1);
    if (it) { it->min_val = 0; it->max_val = 86400; it->step = 15; }

    it = push_item(s, SVIEW_LLM, "LLM & AI", "blend_weight", "Blend weight",
                   "0.00 = pure local learner, 1.00 = pure LLM rank", SETTING_DOUBLE, SET_LLM_BLEND_WEIGHT, -1);
    if (it) { it->min_val = 0.0; it->max_val = 1.0; it->step = 0.05; }

    push_item(s, SVIEW_LLM, "LLM & AI", "sync_now", "Sync now",
              "Trigger an asynchronous ranking refresh", SETTING_ACTION, SET_LLM_SYNC_NOW, -1);

    /* Theme (9 colors + reset) */
    push_item(s, SVIEW_THEME, "Theme", "bg", "Background",
              "Canvas backdrop color (#RRGGBB)", SETTING_COLOR, SET_THEME_BG, -1);
    push_item(s, SVIEW_THEME, "Theme", "surface", "Surface",
              "Default card and tile background color", SETTING_COLOR, SET_THEME_SURFACE, -1);
    push_item(s, SVIEW_THEME, "Theme", "surface_hover", "Hover",
              "Hovered or active card background color", SETTING_COLOR, SET_THEME_SURFACE_HOVER, -1);
    push_item(s, SVIEW_THEME, "Theme", "border", "Border",
              "Card outline and divider color", SETTING_COLOR, SET_THEME_BORDER, -1);
    push_item(s, SVIEW_THEME, "Theme", "accent", "Accent",
              "Center tile fill, focus rings, and highlights", SETTING_COLOR, SET_THEME_ACCENT, -1);
    push_item(s, SVIEW_THEME, "Theme", "text", "Text",
              "Primary foreground ink color", SETTING_COLOR, SET_THEME_TEXT, -1);
    push_item(s, SVIEW_THEME, "Theme", "muted", "Muted",
              "Secondary labels and descriptions", SETTING_COLOR, SET_THEME_MUTED, -1);
    push_item(s, SVIEW_THEME, "Theme", "ok", "Success",
              "Running app dot and saved status color", SETTING_COLOR, SET_THEME_OK, -1);
    push_item(s, SVIEW_THEME, "Theme", "warn", "Warning",
              "Alert borders and error messages", SETTING_COLOR, SET_THEME_WARN, -1);
    push_item(s, SVIEW_THEME, "Theme", "wallpaper", "Wallpaper",
              "Pick image file (+ or right-click to type path)", SETTING_STRING, SET_THEME_WALLPAPER, -1);
    push_item(s, SVIEW_THEME, "Theme", "cell_shape", "Shape",
              "Tile shape: rounded, square, squircle, circle, diamond, hexagon, octagon",
              SETTING_ENUM, SET_THEME_CELL_SHAPE, -1);
    it = push_item(s, SVIEW_THEME, "Theme", "opacity", "Opacity",
                   "Tile transparency over wallpaper (0.20-1.00)", SETTING_DOUBLE, SET_THEME_OPACITY, -1);
    if (it) { it->min_val = 0.20; it->max_val = 1.00; it->step = 0.05; }
    it = push_item(s, SVIEW_THEME, "Theme", "blur", "Blur",
                   "Frosted wallpaper blur radius in px (0-40)", SETTING_INT, SET_THEME_BLUR, -1);
    if (it) { it->min_val = 0; it->max_val = 40; it->step = 2; }
    push_item(s, SVIEW_THEME, "Theme", "reset_theme", "Reset theme",
              "Restore default graphite & teal theme palette", SETTING_ACTION, SET_THEME_RESET, -1);

    /* Mouse and touchpad */
    it = push_item(s, SVIEW_INPUT, "Input", "sensitivity", "Speed",
                   "Mouse and touchpad speed, -1.00 to 1.00 (0 = default)", SETTING_DOUBLE, SET_INPUT_SENSITIVITY, -1);
    if (it) { it->min_val = -1.0; it->max_val = 1.0; it->step = 0.1; }
    push_item(s, SVIEW_INPUT, "Input", "accel_profile", "Acceleration",
              "Pointer acceleration: default, flat or adaptive", SETTING_ENUM, SET_INPUT_ACCEL_PROFILE, -1);
    push_item(s, SVIEW_INPUT, "Input", "natural_scroll", "Natural",
              "Natural scrolling for mice", SETTING_BOOL, SET_INPUT_NATURAL_SCROLL, -1);
    push_item(s, SVIEW_INPUT, "Input", "left_handed", "Left handed",
              "Swap the primary and secondary buttons", SETTING_BOOL, SET_INPUT_LEFT_HANDED, -1);
    it = push_item(s, SVIEW_INPUT, "Input", "scroll_factor", "Mouse scroll",
                   "Mouse scroll speed multiplier (0.1-10)", SETTING_DOUBLE, SET_INPUT_SCROLL_FACTOR, -1);
    if (it) { it->min_val = SPIRAL_SCROLL_FACTOR_MIN; it->max_val = SPIRAL_SCROLL_FACTOR_MAX; it->step = 0.1; }
    push_item(s, SVIEW_INPUT, "Input", "touchpad_natural_scroll", "Pad natural",
              "Natural scrolling for touchpads", SETTING_BOOL, SET_INPUT_TOUCHPAD_NATURAL_SCROLL, -1);
    push_item(s, SVIEW_INPUT, "Input", "tap_to_click", "Tap to click",
              "Tap the touchpad to click", SETTING_BOOL, SET_INPUT_TAP_TO_CLICK, -1);
    push_item(s, SVIEW_INPUT, "Input", "disable_while_typing", "Typing guard",
              "Disable the touchpad while typing", SETTING_BOOL, SET_INPUT_DWT, -1);
    it = push_item(s, SVIEW_INPUT, "Input", "touchpad_scroll_factor", "Pad scroll",
                   "Touchpad scroll speed multiplier (0.1-10)", SETTING_DOUBLE, SET_INPUT_TOUCHPAD_SCROLL_FACTOR, -1);
    if (it) { it->min_val = SPIRAL_SCROLL_FACTOR_MIN; it->max_val = SPIRAL_SCROLL_FACTOR_MAX; it->step = 0.1; }
    push_item(s, SVIEW_INPUT, "Input", "clickfinger_behavior", "Clickfinger",
              "Two-finger press is right click, three-finger press is middle", SETTING_BOOL, SET_INPUT_CLICKFINGER, -1);

    /* Per-widget settings */
    for (size_t i = 0; i < cfg->widget_count; i++) {
        const struct spiral_widget_def *w = &cfg->widgets[i];
        char sec[SPIRAL_STR_SMALL + 16];
        snprintf(sec, sizeof(sec), "Widget: %s", w->title[0] ? w->title : w->id);

        char desc[SPIRAL_STR_MED];
        snprintf(desc, sizeof(desc), "Show widget.%s on the Home spiral", w->id);
        push_item(s, SVIEW_WIDGET_DETAIL, sec, "enabled", "Enabled",
                  desc, SETTING_BOOL, SET_WIDGET_ENABLED, (int)i);

        snprintf(desc, sizeof(desc), "Display title for widget.%s", w->id);
        push_item(s, SVIEW_WIDGET_DETAIL, sec, "title", "Title",
                  desc, SETTING_STRING, SET_WIDGET_TITLE, (int)i);

        snprintf(desc, sizeof(desc), "Short icon label for widget.%s", w->id);
        push_item(s, SVIEW_WIDGET_DETAIL, sec, "icon", "Icon",
                  desc, SETTING_STRING, SET_WIDGET_ICON, (int)i);

        snprintf(desc, sizeof(desc), "Icon and behavior kind for widget.%s", w->id);
        push_item(s, SVIEW_WIDGET_DETAIL, sec, "kind", "Kind",
                  desc, SETTING_ENUM, SET_WIDGET_KIND, (int)i);

        snprintf(desc, sizeof(desc), "Shell command launched for widget.%s", w->id);
        push_item(s, SVIEW_WIDGET_DETAIL, sec, "app_cmd", "Command",
                  desc, SETTING_STRING, SET_WIDGET_APP_CMD, (int)i);

        snprintf(desc, sizeof(desc), "Window app_id hint for widget.%s", w->id);
        push_item(s, SVIEW_WIDGET_DETAIL, sec, "app_id", "App ID",
                  desc, SETTING_STRING, SET_WIDGET_APP_ID, (int)i);

        snprintf(desc, sizeof(desc), "Tile accent color for widget.%s", w->id);
        push_item(s, SVIEW_WIDGET_DETAIL, sec, "accent", "Accent",
                  desc, SETTING_COLOR, SET_WIDGET_ACCENT, (int)i);

        if (w->kind == WIDGET_CUSTOM || w->custom_cmd[0]) {
            snprintf(desc, sizeof(desc), "Optional custom command for widget.%s", w->id);
            push_item(s, SVIEW_WIDGET_DETAIL, sec, "custom_cmd", "Custom cmd",
                      desc, SETTING_STRING, SET_WIDGET_CUSTOM_CMD, (int)i);
        }

        if (!spiral_config_is_builtin_widget_id(w->id)) {
            snprintf(desc, sizeof(desc), "Delete custom widget.%s from config", w->id);
            push_item(s, SVIEW_WIDGET_DETAIL, sec, "remove", "Remove",
                      desc, SETTING_ACTION, SET_WIDGET_REMOVE, (int)i);
        }
    }
}

void spiral_settings_format_value(const struct spiral_setting_item *item,
                                  const struct spiral_config *cfg,
                                  bool mask_secret,
                                  char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!item || !cfg) return;

    const struct spiral_widget_def *w = NULL;
    if (item->widget_idx >= 0 && (size_t)item->widget_idx < cfg->widget_count) {
        w = &cfg->widgets[item->widget_idx];
    }

    switch (item->field) {
    case SET_GEN_MAX_CELLS:          snprintf(out, cap, "%d cells", cfg->max_cells); break;
    case SET_GEN_CELL_SIZE:          short_cell_size(cfg->cell_size, out, cap); break;
    case SET_GEN_CELL_GAP:
        if (cfg->cell_gap < 0) safe_copy(out, cap, "Auto");
        else snprintf(out, cap, "%d px", cfg->cell_gap);
        break;
    case SET_GEN_CELL_SHRINK:        snprintf(out, cap, "%.2f", cfg->cell_shrink); break;
    case SET_GEN_SHOW_NUMBERS:       safe_copy(out, cap, cfg->show_numbers ? "On" : "Off"); break;
    case SET_GEN_VIM_KEYS:           safe_copy(out, cap, cfg->vim_keys ? "On" : "Off"); break;
    case SET_GEN_AUTO_ADD_APPS:      safe_copy(out, cap, cfg->auto_add_apps ? "On" : "Off"); break;
    case SET_GEN_SAVE_NOTIFICATIONS: safe_copy(out, cap, cfg->save_notifications ? "On" : "Off"); break;
    case SET_GEN_AUTO_ADD_MIN_USES:  snprintf(out, cap, "%d use%s", cfg->auto_add_min_uses, cfg->auto_add_min_uses == 1 ? "" : "s"); break;
    case SET_GEN_FONT_FAMILY:        safe_copy(out, cap, cfg->font_family); break;
    case SET_GEN_WEATHER_FETCH:      safe_copy(out, cap, cfg->weather_fetch ? "On" : "Off"); break;
    case SET_GEN_WEATHER_LOCATION:   safe_copy(out, cap, cfg->weather_location); break;
    case SET_GEN_NOTES_PATH:         safe_copy(out, cap, cfg->notes_path); break;
    case SET_GEN_BOOKMARKS_PATH:     safe_copy(out, cap, cfg->bookmarks_path); break;
    case SET_GEN_STATE_PATH:         safe_copy(out, cap, cfg->state_path); break;
    case SET_GEN_EVENTS_PATH:        safe_copy(out, cap, cfg->events_path); break;
    case SET_GEN_WEATHER_CACHE_PATH: safe_copy(out, cap, cfg->weather_cache_path); break;
    case SET_GEN_CONFIG_PATH:        safe_copy(out, cap, cfg->config_path); break;
    case SET_GEN_SCALE:
        if (cfg->scale <= 0.0) safe_copy(out, cap, "Auto");
        else snprintf(out, cap, "%.2fx", cfg->scale);
        break;
    case SET_GEN_LOCK_AFTER:
        if (cfg->lock_after_min <= 0) safe_copy(out, cap, "Never");
        else snprintf(out, cap, "%d min", cfg->lock_after_min);
        break;
    case SET_GEN_SCREEN_OFF:
        if (cfg->screen_off_min <= 0) safe_copy(out, cap, "Never");
        else snprintf(out, cap, "%d min", cfg->screen_off_min);
        break;

    case SET_LLM_PROVIDER:           safe_copy(out, cap, spiral_llm_provider_to_str(cfg->llm.provider)); break;
    case SET_LLM_ENDPOINT:           safe_copy(out, cap, cfg->llm.endpoint); break;
    case SET_LLM_MODEL:
        if (cfg->llm.provider == LLM_PROVIDER_CODEX) {
            safe_copy(out, cap, !cfg->llm.codex_model[0] ? "Codex default" : cfg->llm.codex_model);
        } else if (cfg->llm.provider == LLM_PROVIDER_PI) {
            safe_copy(out, cap, !cfg->llm.pi_model[0] ? "Pi default" : cfg->llm.pi_model);
        } else if (cfg->llm.provider == LLM_PROVIDER_CLAUDE) {
            safe_copy(out, cap, cfg->llm.claude_model[0] ? cfg->llm.claude_model :
                      SPIRAL_CLAUDE_DEFAULT_MODEL " (default)");
        } else {
            safe_copy(out, cap, cfg->llm.model);
        }
        break;
    case SET_LLM_API_KEY:
        if (mask_secret && cfg->llm.api_key[0]) {
            size_t len = strlen(cfg->llm.api_key);
            if (len > 10) len = 10;
            size_t pos = 0;
            for (size_t i = 0; i < len && pos + 4 < cap; i++) {
                memcpy(out + pos, "\xe2\x80\xa2", 3);
                pos += 3;
            }
            out[pos] = '\0';
        } else {
            safe_copy(out, cap, cfg->llm.api_key);
        }
        break;
    case SET_LLM_TIMEOUT_MS:         snprintf(out, cap, "%d ms", cfg->llm.timeout_ms); break;
    case SET_LLM_SYNC_INTERVAL:      snprintf(out, cap, "%d s", cfg->llm.sync_interval_sec); break;
    case SET_LLM_BLEND_WEIGHT:       snprintf(out, cap, "%.2f", cfg->llm.blend_weight); break;
    case SET_LLM_SYNC_NOW:           safe_copy(out, cap, "Trigger sync"); break;

    case SET_THEME_BG:               safe_copy(out, cap, cfg->theme.bg_hex); break;
    case SET_THEME_SURFACE:          safe_copy(out, cap, cfg->theme.surface_hex); break;
    case SET_THEME_SURFACE_HOVER:    safe_copy(out, cap, cfg->theme.surface_hover_hex); break;
    case SET_THEME_BORDER:           safe_copy(out, cap, cfg->theme.border_hex); break;
    case SET_THEME_ACCENT:           safe_copy(out, cap, cfg->theme.accent_hex); break;
    case SET_THEME_TEXT:             safe_copy(out, cap, cfg->theme.text_hex); break;
    case SET_THEME_MUTED:            safe_copy(out, cap, cfg->theme.muted_hex); break;
    case SET_THEME_OK:               safe_copy(out, cap, cfg->theme.ok_hex); break;
    case SET_THEME_WARN:             safe_copy(out, cap, cfg->theme.warn_hex); break;
    case SET_THEME_WALLPAPER:        safe_copy(out, cap, cfg->theme.wallpaper_path); break;
    case SET_THEME_CELL_SHAPE:       safe_copy(out, cap, spiral_cell_shape_to_str(cfg->theme.cell_shape)); break;
    case SET_THEME_OPACITY:          snprintf(out, cap, "%.2f", cfg->theme.opacity); break;
    case SET_THEME_BLUR:             snprintf(out, cap, "%d px", cfg->theme.blur); break;
    case SET_THEME_RESET:            safe_copy(out, cap, "Defaults"); break;

    case SET_ACT_ADD_WIDGET:         safe_copy(out, cap, "New custom"); break;
    case SET_ACT_RESET_ALL:          safe_copy(out, cap, "Defaults"); break;
    case SET_ACT_SAVE:               safe_copy(out, cap, "Write config"); break;

    case SET_WIDGET_ENABLED:         safe_copy(out, cap, (w && w->enabled) ? "On" : "Off"); break;
    case SET_WIDGET_TITLE:           safe_copy(out, cap, w ? w->title : ""); break;
    case SET_WIDGET_ICON:            safe_copy(out, cap, w ? w->icon : ""); break;
    case SET_WIDGET_KIND:            safe_copy(out, cap, w ? spiral_widget_kind_to_str(w->kind) : ""); break;
    case SET_WIDGET_APP_CMD:         safe_copy(out, cap, w ? w->app_cmd : ""); break;
    case SET_WIDGET_APP_ID:          safe_copy(out, cap, w ? w->app_id : ""); break;
    case SET_WIDGET_ACCENT:          safe_copy(out, cap, w ? w->accent_hex : ""); break;
    case SET_WIDGET_CUSTOM_CMD:      safe_copy(out, cap, w ? w->custom_cmd : ""); break;
    case SET_WIDGET_REMOVE:          safe_copy(out, cap, "Delete tile"); break;

    case SET_INPUT_SENSITIVITY:      snprintf(out, cap, "%.2f", cfg->input.sensitivity); break;
    case SET_INPUT_ACCEL_PROFILE:
        safe_copy(out, cap, cfg->input.accel_profile == ACCEL_PROFILE_DEFAULT
                  ? "default" : spiral_accel_profile_to_str(cfg->input.accel_profile));
        break;
    case SET_INPUT_NATURAL_SCROLL:   safe_copy(out, cap, cfg->input.natural_scroll ? "On" : "Off"); break;
    case SET_INPUT_LEFT_HANDED:      safe_copy(out, cap, cfg->input.left_handed ? "On" : "Off"); break;
    case SET_INPUT_SCROLL_FACTOR:    snprintf(out, cap, "%.2f", cfg->input.scroll_factor); break;
    case SET_INPUT_TOUCHPAD_NATURAL_SCROLL: safe_copy(out, cap, cfg->input.touchpad_natural_scroll ? "On" : "Off"); break;
    case SET_INPUT_TAP_TO_CLICK:     safe_copy(out, cap, cfg->input.tap_to_click ? "On" : "Off"); break;
    case SET_INPUT_DWT:              safe_copy(out, cap, cfg->input.disable_while_typing ? "On" : "Off"); break;
    case SET_INPUT_TOUCHPAD_SCROLL_FACTOR: snprintf(out, cap, "%.2f", cfg->input.touchpad_scroll_factor); break;
    case SET_INPUT_CLICKFINGER:      safe_copy(out, cap, cfg->input.clickfinger_behavior ? "On" : "Off"); break;
    }
}

static bool setting_visible(const struct spiral_setting_item *it,
                            const struct spiral_config *cfg) {
    if (cfg->llm.provider == LLM_PROVIDER_CODEX || cfg->llm.provider == LLM_PROVIDER_PI ||
        cfg->llm.provider == LLM_PROVIDER_CLAUDE) {
        return it->field != SET_LLM_ENDPOINT && it->field != SET_LLM_API_KEY;
    }
    return true;
}

static bool item_matches_query(const struct spiral_setting_item *it,
                               const struct spiral_config *cfg,
                               const char *query) {
    if (!query || !query[0]) return true;
    char val[SPIRAL_STR_LONG];
    spiral_settings_format_value(it, cfg, false, val, sizeof(val));

    const char *p = query;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        size_t len = (size_t)(p - start);

        bool hit = contains_ci_range(it->label, start, len) ||
                   contains_ci_range(it->key, start, len) ||
                   contains_ci_range(it->section, start, len) ||
                   contains_ci_range(it->description, start, len) ||
                   (!it->secret && contains_ci_range(val, start, len));
        if (!hit) return false;
    }
    return true;
}

static void push_cell(struct spiral_settings *s, const struct spiral_settings_cell *cell) {
    if (s->cell_count >= SPIRAL_MAX_CELLS) return;
    s->cells[s->cell_count++] = *cell;
}

static void push_setting_cell(struct spiral_settings *s,
                              const struct spiral_config *cfg,
                              int item_idx,
                              bool show_section) {
    if (s->cell_count >= SPIRAL_MAX_CELLS) return;
    const struct spiral_setting_item *it = &s->items[item_idx];
    struct spiral_settings_cell c;
    memset(&c, 0, sizeof(c));
    c.kind = SCELL_SETTING;
    c.value = item_idx;
    c.widget_kind = -1;
    safe_copy(c.title, sizeof(c.title), it->label);

    char val[SPIRAL_STR_LONG];
    spiral_settings_format_value(it, cfg, true, val, sizeof(val));
    if (!val[0]) safe_copy(val, sizeof(val), "(empty)");

    if (show_section) {
        const char *sec = (strncmp(it->section, "Widget: ", 8) == 0)
                          ? it->section + 8 : it->section;
        snprintf(c.subline, sizeof(c.subline), "%.48s · %.96s", sec, val);
    } else {
        safe_copy(c.subline, sizeof(c.subline), val);
    }

    c.muted_tile = it->readonly;
    c.is_danger = (it->field == SET_WIDGET_REMOVE);

    if (it->field == SET_GEN_NOTES_PATH || it->field == SET_GEN_BOOKMARKS_PATH ||
        it->field == SET_GEN_STATE_PATH || it->field == SET_GEN_EVENTS_PATH ||
        it->field == SET_GEN_WEATHER_CACHE_PATH || it->field == SET_GEN_CONFIG_PATH ||
        it->field == SET_THEME_WALLPAPER) {
        c.is_path = true;
    }

    if (it->type == SETTING_COLOR) {
        c.is_color = true;
        if (spiral_is_valid_hex_color(val)) {
            safe_copy(c.accent_hex, sizeof(c.accent_hex), val);
        }
    } else if (it->type == SETTING_BOOL) {
        bool on = (strcmp(val, "On") == 0);
        c.has_dot = true;
        c.dot_ok = on;
        if (!on) c.muted_tile = true;
    } else if (it->widget_idx >= 0 && (size_t)it->widget_idx < cfg->widget_count) {
        safe_copy(c.accent_hex, sizeof(c.accent_hex), cfg->widgets[it->widget_idx].accent_hex);
        if (it->field == SET_WIDGET_KIND) c.widget_kind = (int)cfg->widgets[it->widget_idx].kind;
    } else if (it->view == SVIEW_INPUT) {
        safe_copy(c.accent_hex, sizeof(c.accent_hex), "#ffb4a2");
    } else if (it->view == SVIEW_LLM) {
        safe_copy(c.accent_hex, sizeof(c.accent_hex), "#bba4ff");
    } else if (it->view == SVIEW_GENERAL) {
        safe_copy(c.accent_hex, sizeof(c.accent_hex),
                  (it->field == SET_GEN_WEATHER_FETCH || it->field == SET_GEN_WEATHER_LOCATION ||
                   it->field == SET_GEN_WEATHER_CACHE_PATH) ? "#7ee787" : "#94b8ff");
    }

    push_cell(s, &c);
}

static void push_action_cell(struct spiral_settings *s,
                             enum spiral_settings_action act,
                             const char *title,
                             const char *subline,
                             const char *accent,
                             bool has_dot,
                             bool dot_ok) {
    struct spiral_settings_cell c;
    memset(&c, 0, sizeof(c));
    c.kind = SCELL_ACTION;
    c.value = (int)act;
    c.widget_kind = -1;
    safe_copy(c.title, sizeof(c.title), title);
    safe_copy(c.subline, sizeof(c.subline), subline);
    safe_copy(c.accent_hex, sizeof(c.accent_hex), accent);
    c.has_dot = has_dot;
    c.dot_ok = dot_ok;
    push_cell(s, &c);
}

static void push_category_cell(struct spiral_settings *s,
                               enum spiral_settings_view view,
                               const char *title,
                               const char *subline,
                               const char *accent,
                               bool is_color) {
    struct spiral_settings_cell c;
    memset(&c, 0, sizeof(c));
    c.kind = SCELL_CATEGORY;
    c.value = (int)view;
    c.widget_kind = -1;
    safe_copy(c.title, sizeof(c.title), title);
    safe_copy(c.subline, sizeof(c.subline), subline);
    safe_copy(c.accent_hex, sizeof(c.accent_hex), accent);
    c.is_color = is_color;
    push_cell(s, &c);
}

static void build_cells(struct spiral_settings *s, const struct spiral_config *cfg) {
    int prev_kind = -1, prev_val = -1;
    if (s->selected_rank >= 0 && s->selected_rank < s->cell_count) {
        prev_kind = (int)s->cells[s->selected_rank].kind;
        prev_val = s->cells[s->selected_rank].value;
    }

    s->cell_count = 0;
    s->match_count = 0;

    bool filtering = (s->search_query[0] != '\0');
    char sz[32];
    short_cell_size(cfg->cell_size, sz, sizeof(sz));

    int active_widgets = 0;
    for (size_t i = 0; i < cfg->widget_count; i++) {
        if (cfg->widgets[i].enabled) active_widgets++;
    }

    /* Center hub (rank 0) */
    struct spiral_settings_cell hub;
    memset(&hub, 0, sizeof(hub));
    hub.kind = SCELL_HUB;
    hub.value = (int)s->view;
    hub.widget_kind = -1;

    if (filtering) {
        safe_copy(hub.title, sizeof(hub.title), "Search");
        s->cell_count = 1; /* Reserve rank 0 for the center Search hub */
        for (size_t i = 0; i < s->item_count; i++) {
            if (!setting_visible(&s->items[i], cfg) ||
                !item_matches_query(&s->items[i], cfg, s->search_query)) continue;
            s->match_count++;
            if (s->cell_count < SPIRAL_MAX_CELLS) {
                push_setting_cell(s, cfg, (int)i, true);
            }
        }
        if (s->match_count == 0) {
            safe_copy(hub.subline, sizeof(hub.subline), "No matches");
        } else if (s->match_count > SPIRAL_MAX_CELLS - 1) {
            snprintf(hub.subline, sizeof(hub.subline), "%zu matches (showing %d)",
                     s->match_count, SPIRAL_MAX_CELLS - 1);
        } else {
            snprintf(hub.subline, sizeof(hub.subline), "%zu match%s",
                     s->match_count, s->match_count == 1 ? "" : "es");
        }
        s->cells[0] = hub;
    } else {
        /* Placeholder slot 0; filled below per view */
        s->cell_count = 1;

        switch (s->view) {
        case SVIEW_ROOT: {
            safe_copy(hub.title, sizeof(hub.title), "Settings");
            if (s->status_msg[0]) {
                safe_copy(hub.subline, sizeof(hub.subline), s->status_msg);
            } else {
                snprintf(hub.subline, sizeof(hub.subline), "%d cells · %s · / search",
                         cfg->max_cells, sz);
            }
            hub.has_dot = s->dirty;
            hub.dot_ok = false;

            char gen_sub[64];
            snprintf(gen_sub, sizeof(gen_sub), "%d cells · %s", cfg->max_cells, sz);
            push_category_cell(s, SVIEW_GENERAL, "General", gen_sub, "#94b8ff", false);

            char llm_sub[64];
            if (cfg->llm.provider == LLM_PROVIDER_NONE) safe_copy(llm_sub, sizeof(llm_sub), "Local ML only");
            else if (cfg->llm.provider == LLM_PROVIDER_CODEX) safe_copy(llm_sub, sizeof(llm_sub), "ChatGPT via Codex");
            else if (cfg->llm.provider == LLM_PROVIDER_PI) safe_copy(llm_sub, sizeof(llm_sub), "Pi");
            else if (cfg->llm.provider == LLM_PROVIDER_CLAUDE) safe_copy(llm_sub, sizeof(llm_sub), "Claude Code");
            else safe_copy(llm_sub, sizeof(llm_sub), cfg->llm.model[0] ? cfg->llm.model : spiral_llm_provider_to_str(cfg->llm.provider));
            push_category_cell(s, SVIEW_LLM, "LLM & AI", llm_sub, "#bba4ff", false);

            push_category_cell(s, SVIEW_THEME, "Theme", cfg->theme.accent_hex, cfg->theme.accent_hex, true);

            char wid_sub[64];
            snprintf(wid_sub, sizeof(wid_sub), "%d of %zu active", active_widgets, cfg->widget_count);
            push_category_cell(s, SVIEW_WIDGETS, "Widgets", wid_sub, "#f4a6cb", false);
            push_category_cell(s, SVIEW_INPUT, "Input", "Mouse · Touchpad", "#ffb4a2", false);

            push_action_cell(s, SACT_SAVE, "Save",
                             s->dirty ? "Unsaved changes" : "Saved",
                             s->dirty ? cfg->theme.warn_hex : cfg->theme.ok_hex,
                             true, !s->dirty);
            push_action_cell(s, SACT_ADD_WIDGET, "Add Widget", "New custom", "#7ee787", false, false);
            push_action_cell(s, SACT_RESET_ALL, "Reset", "Defaults", cfg->theme.warn_hex, false, false);
            push_action_cell(s, SACT_HOME, "Home", "Return", "#89d2ff", false, false);
            break;
        }
        case SVIEW_GENERAL:
            safe_copy(hub.title, sizeof(hub.title), "General");
            safe_copy(hub.subline, sizeof(hub.subline),
                      s->status_msg[0] ? s->status_msg : "/ search · Esc back");
            for (size_t i = 0; i < s->item_count; i++) {
                if (s->items[i].view == SVIEW_GENERAL) push_setting_cell(s, cfg, (int)i, false);
            }
            push_action_cell(s, SACT_BACK, "Back", "Settings", "#89d2ff", false, false);
            break;

        case SVIEW_LLM:
            safe_copy(hub.title, sizeof(hub.title), "LLM & AI");
            safe_copy(hub.subline, sizeof(hub.subline),
                      s->status_msg[0] ? s->status_msg : "Esc back · / search");
            for (size_t i = 0; i < s->item_count; i++) {
                if (s->items[i].view == SVIEW_LLM && setting_visible(&s->items[i], cfg)) {
                    push_setting_cell(s, cfg, (int)i, false);
                }
            }
            break;

        case SVIEW_THEME:
            safe_copy(hub.title, sizeof(hub.title), "Theme");
            safe_copy(hub.subline, sizeof(hub.subline),
                      s->status_msg[0] ? s->status_msg : cfg->theme.accent_hex);
            for (size_t i = 0; i < s->item_count; i++) {
                if (s->items[i].view == SVIEW_THEME) push_setting_cell(s, cfg, (int)i, false);
            }
            push_action_cell(s, SACT_BACK, "Back", "Settings", "#89d2ff", false, false);
            break;

        case SVIEW_INPUT:
            safe_copy(hub.title, sizeof(hub.title), "Input");
            safe_copy(hub.subline, sizeof(hub.subline),
                      s->status_msg[0] ? s->status_msg : "Mouse · Touchpad");
            for (size_t i = 0; i < s->item_count; i++) {
                if (s->items[i].view == SVIEW_INPUT) push_setting_cell(s, cfg, (int)i, false);
            }
            push_action_cell(s, SACT_BACK, "Back", "Settings", "#89d2ff", false, false);
            break;

        case SVIEW_WIDGETS:
            safe_copy(hub.title, sizeof(hub.title), "Widgets");
            if (s->status_msg[0]) {
                safe_copy(hub.subline, sizeof(hub.subline), s->status_msg);
            } else {
                snprintf(hub.subline, sizeof(hub.subline), "%d of %zu active", active_widgets, cfg->widget_count);
            }
            for (size_t i = 0; i < cfg->widget_count; i++) {
                const struct spiral_widget_def *w = &cfg->widgets[i];
                struct spiral_settings_cell c;
                memset(&c, 0, sizeof(c));
                c.kind = SCELL_WIDGET;
                c.value = (int)i;
                c.widget_kind = (int)w->kind;
                safe_copy(c.title, sizeof(c.title), w->title[0] ? w->title : w->id);
                safe_copy(c.subline, sizeof(c.subline),
                          w->enabled ? (w->auto_added ? "Auto-added" : spiral_widget_kind_to_str(w->kind))
                                     : (w->auto_added ? "Disabled · Auto" : "Disabled"));
                safe_copy(c.accent_hex, sizeof(c.accent_hex), w->accent_hex);
                c.has_dot = true;
                c.dot_ok = w->enabled;
                c.muted_tile = !w->enabled;
                push_cell(s, &c);
            }
            push_action_cell(s, SACT_ADD_WIDGET, "Add Widget", "New custom", "#7ee787", false, false);
            push_action_cell(s, SACT_BACK, "Back", "Settings", "#89d2ff", false, false);
            break;

        case SVIEW_WIDGET_DETAIL: {
            int widx = s->selected_widget_idx;
            if (widx < 0 || (size_t)widx >= cfg->widget_count) {
                s->view = SVIEW_WIDGETS;
                build_cells(s, cfg);
                return;
            }
            const struct spiral_widget_def *w = &cfg->widgets[widx];
            hub.widget_kind = (int)w->kind;
            safe_copy(hub.title, sizeof(hub.title), w->title[0] ? w->title : w->id);
            safe_copy(hub.subline, sizeof(hub.subline),
                      s->status_msg[0] ? s->status_msg : (w->enabled ? "Enabled" : "Disabled"));
            for (size_t i = 0; i < s->item_count; i++) {
                if (s->items[i].view == SVIEW_WIDGET_DETAIL && s->items[i].widget_idx == widx) {
                    push_setting_cell(s, cfg, (int)i, false);
                }
            }
            push_action_cell(s, SACT_BACK, "Back", "Widgets", "#89d2ff", false, false);
            break;
        }
        }
        s->cells[0] = hub;
    }

    int next_sel = 0;
    if (prev_kind >= 0) {
        for (int r = 0; r < s->cell_count; r++) {
            if ((int)s->cells[r].kind == prev_kind && s->cells[r].value == prev_val) {
                next_sel = r;
                break;
            }
        }
    }
    if (next_sel >= s->cell_count) next_sel = 0;
    s->selected_rank = next_sel;
}

void spiral_settings_rebuild(struct spiral_settings *s, const struct spiral_config *cfg) {
    if (!s || !cfg) return;
    build_items(s, cfg);
    build_cells(s, cfg);
}

void spiral_settings_compute_layout(struct spiral_settings *s, const struct spiral_config *cfg,
                                    int width, int height) {
    if (!s || !cfg) return;
    spiral_layout_ui(&s->layout, s->cell_count, width, height,
                     cfg->cell_size, cfg->cell_shrink, cfg->cell_gap);
}

void spiral_settings_init(struct spiral_settings *s, const struct spiral_config *cfg) {
    memset(s, 0, sizeof(*s));
    s->view = SVIEW_ROOT;
    s->selected_widget_idx = -1;
    s->selected_rank = 0;
    s->edit_item_idx = -1;
    s->auto_save = true;
    spiral_settings_rebuild(s, cfg);
}

void spiral_settings_set_view(struct spiral_settings *s,
                              const struct spiral_config *cfg,
                              enum spiral_settings_view view,
                              int widget_idx) {
    if (!s || !cfg) return;
    if (s->editing) spiral_settings_cancel_edit(s);
    s->search_active = false;
    s->search_query[0] = '\0';
    s->search_len = 0;
    s->view = view;
    s->selected_widget_idx = (view == SVIEW_WIDGET_DETAIL) ? widget_idx : -1;
    s->selected_rank = 0;
    s->pointer_on_cell = false;
    set_status(s, "", false);
    build_cells(s, cfg);
}

static void focus_top_match(struct spiral_settings *s) {
    if (s->cell_count > 1) {
        s->selected_rank = 1;
        s->active_is_keyboard = true;
    } else {
        s->selected_rank = 0;
        s->active_is_keyboard = false;
    }
}

void spiral_settings_set_search(struct spiral_settings *s,
                                const struct spiral_config *cfg,
                                const char *query) {
    if (!s || !cfg) return;
    safe_copy(s->search_query, sizeof(s->search_query), query);
    s->search_len = strlen(s->search_query);
    set_status(s, "", false);
    build_cells(s, cfg);
    focus_top_match(s);
}

void spiral_settings_clear_search(struct spiral_settings *s,
                                  const struct spiral_config *cfg) {
    if (!s || !cfg) return;
    s->search_active = false;
    s->search_query[0] = '\0';
    s->search_len = 0;
    s->selected_rank = 0;
    set_status(s, "", false);
    build_cells(s, cfg);
}

void spiral_settings_begin_search(struct spiral_settings *s) {
    if (!s) return;
    if (s->editing) spiral_settings_cancel_edit(s);
    s->search_active = true;
    s->pointer_on_cell = false;
    focus_top_match(s);
    set_status(s, "", false);
}

void spiral_settings_search_append(struct spiral_settings *s,
                                   const struct spiral_config *cfg,
                                   const char *utf8) {
    if (!s || !cfg || !utf8 || !utf8[0]) return;
    size_t add = strlen(utf8);
    if (s->search_len + add >= sizeof(s->search_query)) return;
    memcpy(s->search_query + s->search_len, utf8, add + 1);
    s->search_len += add;
    set_status(s, "", false);
    build_cells(s, cfg);
    focus_top_match(s);
}

void spiral_settings_search_backspace(struct spiral_settings *s,
                                      const struct spiral_config *cfg) {
    if (!s || !cfg || s->search_len == 0) return;
    utf8_pop(s->search_query, &s->search_len);
    set_status(s, "", false);
    build_cells(s, cfg);
    focus_top_match(s);
}

static void format_raw_edit_value(const struct spiral_setting_item *item,
                                  const struct spiral_config *cfg,
                                  char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (item->type == SETTING_INT) {
        switch (item->field) {
        case SET_GEN_MAX_CELLS:     snprintf(out, cap, "%d", cfg->max_cells); break;
        case SET_GEN_CELL_SIZE:     snprintf(out, cap, "%d", cfg->cell_size); break;
        case SET_GEN_CELL_GAP:          snprintf(out, cap, "%d", cfg->cell_gap); break;
        case SET_GEN_AUTO_ADD_MIN_USES: snprintf(out, cap, "%d", cfg->auto_add_min_uses); break;
        case SET_GEN_LOCK_AFTER:        snprintf(out, cap, "%d", cfg->lock_after_min); break;
        case SET_GEN_SCREEN_OFF:        snprintf(out, cap, "%d", cfg->screen_off_min); break;
        case SET_LLM_TIMEOUT_MS:        snprintf(out, cap, "%d", cfg->llm.timeout_ms); break;
        case SET_LLM_SYNC_INTERVAL: snprintf(out, cap, "%d", cfg->llm.sync_interval_sec); break;
        case SET_THEME_BLUR:        snprintf(out, cap, "%d", cfg->theme.blur); break;
        default: break;
        }
        return;
    }
    if (item->type == SETTING_DOUBLE) {
        if (item->field == SET_LLM_BLEND_WEIGHT) snprintf(out, cap, "%.2f", cfg->llm.blend_weight);
        else if (item->field == SET_GEN_CELL_SHRINK) snprintf(out, cap, "%.2f", cfg->cell_shrink);
        else if (item->field == SET_GEN_SCALE) snprintf(out, cap, "%.2f", cfg->scale);
        else if (item->field == SET_THEME_OPACITY) snprintf(out, cap, "%.2f", cfg->theme.opacity);
        else spiral_settings_format_value(item, cfg, false, out, cap);
        return;
    }
    if (item->field == SET_LLM_MODEL && cfg->llm.provider == LLM_PROVIDER_CODEX) {
        safe_copy(out, cap, cfg->llm.codex_model);
        return;
    }
    if (item->field == SET_LLM_MODEL && cfg->llm.provider == LLM_PROVIDER_PI) {
        safe_copy(out, cap, cfg->llm.pi_model);
        return;
    }
    if (item->field == SET_LLM_MODEL && cfg->llm.provider == LLM_PROVIDER_CLAUDE) {
        safe_copy(out, cap, cfg->llm.claude_model);
        return;
    }
    spiral_settings_format_value(item, cfg, false, out, cap);
}

static unsigned maybe_autosave(struct spiral_settings *s,
                               const struct spiral_config *cfg,
                               unsigned chg) {
    if ((chg & SETTINGS_CHG_CONFIG) == 0) return chg;
    s->dirty = true;
    if (s->auto_save) {
        if (spiral_config_save(cfg, NULL)) {
            s->dirty = false;
            chg |= SETTINGS_CHG_SAVED;
            set_status(s, "Saved", false);
        } else {
            set_status(s, "Save failed", true);
        }
    } else {
        set_status(s, "Unsaved", false);
    }
    return chg;
}

unsigned spiral_settings_save(struct spiral_settings *s, const struct spiral_config *cfg) {
    if (!s || !cfg) return SETTINGS_CHG_NONE;
    if (spiral_config_save(cfg, NULL)) {
        s->dirty = false;
        set_status(s, "Saved", false);
        build_cells(s, cfg);
        return SETTINGS_CHG_SAVED;
    }
    set_status(s, "Save failed", true);
    build_cells(s, cfg);
    return SETTINGS_CHG_NONE;
}

unsigned spiral_settings_reset_all(struct spiral_settings *s, struct spiral_config *cfg) {
    if (!s || !cfg) return SETTINGS_CHG_NONE;
    char saved_path[SPIRAL_STR_LONG];
    safe_copy(saved_path, sizeof(saved_path), cfg->config_path);
    spiral_config_init_defaults(cfg);
    if (saved_path[0]) safe_copy(cfg->config_path, sizeof(cfg->config_path), saved_path);
    s->editing = false;
    s->edit_item_idx = -1;
    s->selected_widget_idx = -1;
    if (s->view == SVIEW_WIDGET_DETAIL) s->view = SVIEW_WIDGETS;
    unsigned chg = maybe_autosave(s, cfg, SETTINGS_CHG_CONFIG | SETTINGS_CHG_LLM | SETTINGS_CHG_WIDGETS);
    if (!s->status_is_error) set_status(s, "Defaults restored", false);
    spiral_settings_rebuild(s, cfg);
    return chg;
}

static unsigned apply_theme_reset(struct spiral_settings *s, struct spiral_config *cfg) {
    safe_copy(cfg->theme.bg_hex, sizeof(cfg->theme.bg_hex), "#0e1014");
    safe_copy(cfg->theme.surface_hex, sizeof(cfg->theme.surface_hex), "#1a1d23");
    safe_copy(cfg->theme.surface_hover_hex, sizeof(cfg->theme.surface_hover_hex), "#23272e");
    safe_copy(cfg->theme.border_hex, sizeof(cfg->theme.border_hex), "#30343c");
    safe_copy(cfg->theme.accent_hex, sizeof(cfg->theme.accent_hex), "#86efd0");
    safe_copy(cfg->theme.text_hex, sizeof(cfg->theme.text_hex), "#f4f5f7");
    safe_copy(cfg->theme.muted_hex, sizeof(cfg->theme.muted_hex), "#a5abb6");
    safe_copy(cfg->theme.ok_hex, sizeof(cfg->theme.ok_hex), "#80deae");
    safe_copy(cfg->theme.warn_hex, sizeof(cfg->theme.warn_hex), "#ffca79");
    cfg->theme.wallpaper_path[0] = '\0';
    cfg->theme.cell_shape = CELL_SHAPE_ROUNDED;
    cfg->theme.opacity = 0.82;
    cfg->theme.blur = 16;
    unsigned chg = maybe_autosave(s, cfg, SETTINGS_CHG_CONFIG);
    if (!s->status_is_error) set_status(s, "Theme reset", false);
    spiral_settings_rebuild(s, cfg);
    return chg;
}

static int next_widget_kind(int cur, int dir) {
    static const int kinds[] = {
        WIDGET_CLOCK, WIDGET_SYSTEM, WIDGET_NOTES, WIDGET_TERMINAL,
        WIDGET_MEDIA, WIDGET_WEB, WIDGET_NETWORK, WIDGET_FILES,
        WIDGET_LAUNCHER, WIDGET_WEATHER, WIDGET_AI, WIDGET_SETTINGS,
        WIDGET_NOTIFICATIONS, WIDGET_CUSTOM
    };
    int n = (int)(sizeof(kinds) / sizeof(kinds[0]));
    int pos = 0;
    for (int i = 0; i < n; i++) {
        if (kinds[i] == cur) {
            pos = i;
            break;
        }
    }
    return kinds[(pos + dir + n) % n];
}

/* Auto <-> 1.00 <-> 1.25 ... 3.00 */
static double step_scale(double cur, int dir) {
    if (dir >= 0) return cur <= 0.0 ? 1.0 : spiral_normalize_scale(cur + 0.25);
    return cur <= 1.0 ? 0.0 : spiral_normalize_scale(cur - 0.25);
}

static unsigned step_item(struct spiral_settings *s,
                          struct spiral_config *cfg,
                          int item_idx,
                          int dir) {
    if (item_idx < 0 || (size_t)item_idx >= s->item_count) return SETTINGS_CHG_NONE;
    const struct spiral_setting_item *it = &s->items[item_idx];
    if (it->readonly) return SETTINGS_CHG_NONE;

    unsigned chg = SETTINGS_CHG_NONE;
    struct spiral_widget_def *w = NULL;
    if (it->widget_idx >= 0 && (size_t)it->widget_idx < cfg->widget_count) {
        w = &cfg->widgets[it->widget_idx];
    }

    switch (it->field) {
    case SET_GEN_MAX_CELLS: {
        int next = spiral_step_max_cells(cfg->max_cells, dir);
        if (next != cfg->max_cells) {
            cfg->max_cells = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_GEN_CELL_SIZE: {
        int next = spiral_next_cell_size_preset(cfg->cell_size, dir);
        if (next != cfg->cell_size) {
            cfg->cell_size = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_GEN_CELL_GAP: {
        int next = cfg->cell_gap;
        if (dir >= 0) next = (next < 0) ? 0 : next + 2;
        else next = (next <= 0) ? -1 : next - 2;
        next = spiral_normalize_cell_gap(next);
        if (next != cfg->cell_gap) {
            cfg->cell_gap = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_GEN_CELL_SHRINK: {
        double next = round((cfg->cell_shrink + (dir >= 0 ? 0.01 : -0.01)) * 100.0) / 100.0;
        next = spiral_normalize_cell_shrink(next);
        if (fabs(next - cfg->cell_shrink) > 1e-6) {
            cfg->cell_shrink = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_GEN_SCALE: {
        double next = step_scale(cfg->scale, dir);
        if (fabs(next - cfg->scale) > 1e-6) {
            cfg->scale = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_GEN_LOCK_AFTER: {
        int next = spiral_normalize_lock_after(cfg->lock_after_min + (dir >= 0 ? 5 : -5));
        if (next != cfg->lock_after_min) {
            cfg->lock_after_min = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_GEN_SCREEN_OFF: {
        int next = spiral_normalize_screen_off(cfg->screen_off_min + (dir >= 0 ? 5 : -5));
        if (next != cfg->screen_off_min) {
            cfg->screen_off_min = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_THEME_CELL_SHAPE: {
        int next = ((int)cfg->theme.cell_shape + (dir >= 0 ? 1 : -1) + CELL_SHAPE_COUNT) % CELL_SHAPE_COUNT;
        cfg->theme.cell_shape = (enum spiral_cell_shape)next;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    }
    case SET_THEME_OPACITY: {
        double next = round((cfg->theme.opacity + (dir >= 0 ? 0.05 : -0.05)) * 100.0) / 100.0;
        if (next < 0.20) next = 0.20;
        if (next > 1.00) next = 1.00;
        if (fabs(next - cfg->theme.opacity) > 1e-6) {
            cfg->theme.opacity = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_THEME_BLUR: {
        int next = cfg->theme.blur + (dir >= 0 ? 2 : -2);
        if (next < 0) next = 0;
        if (next > 40) next = 40;
        if (next != cfg->theme.blur) {
            cfg->theme.blur = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_INPUT_SENSITIVITY: {
        double next = round((cfg->input.sensitivity + (dir >= 0 ? 0.1 : -0.1)) * 100.0) / 100.0;
        next = spiral_normalize_sensitivity(next);
        if (fabs(next - cfg->input.sensitivity) > 1e-6) {
            cfg->input.sensitivity = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_INPUT_SCROLL_FACTOR:
    case SET_INPUT_TOUCHPAD_SCROLL_FACTOR: {
        double *factor = it->field == SET_INPUT_SCROLL_FACTOR
                         ? &cfg->input.scroll_factor : &cfg->input.touchpad_scroll_factor;
        double next = round((*factor + (dir >= 0 ? 0.1 : -0.1)) * 100.0) / 100.0;
        next = spiral_normalize_scroll_factor(next);
        if (fabs(next - *factor) > 1e-6) {
            *factor = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_INPUT_ACCEL_PROFILE:
        cfg->input.accel_profile = (enum spiral_accel_profile)
            (((int)cfg->input.accel_profile + (dir >= 0 ? 1 : -1) + ACCEL_PROFILE_COUNT) % ACCEL_PROFILE_COUNT);
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_INPUT_NATURAL_SCROLL:
        cfg->input.natural_scroll = !cfg->input.natural_scroll;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_INPUT_LEFT_HANDED:
        cfg->input.left_handed = !cfg->input.left_handed;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_INPUT_TOUCHPAD_NATURAL_SCROLL:
        cfg->input.touchpad_natural_scroll = !cfg->input.touchpad_natural_scroll;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_INPUT_TAP_TO_CLICK:
        cfg->input.tap_to_click = !cfg->input.tap_to_click;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_INPUT_DWT:
        cfg->input.disable_while_typing = !cfg->input.disable_while_typing;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_INPUT_CLICKFINGER:
        cfg->input.clickfinger_behavior = !cfg->input.clickfinger_behavior;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_GEN_SHOW_NUMBERS:
        cfg->show_numbers = !cfg->show_numbers;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_GEN_VIM_KEYS:
        cfg->vim_keys = !cfg->vim_keys;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_GEN_SAVE_NOTIFICATIONS:
        cfg->save_notifications = !cfg->save_notifications;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_GEN_AUTO_ADD_APPS:
        cfg->auto_add_apps = !cfg->auto_add_apps;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_GEN_AUTO_ADD_MIN_USES: {
        int next = cfg->auto_add_min_uses + (dir >= 0 ? 1 : -1);
        if (next < 1) next = 1;
        if (next > 20) next = 20;
        if (next != cfg->auto_add_min_uses) {
            cfg->auto_add_min_uses = next;
            chg |= SETTINGS_CHG_CONFIG;
        }
        break;
    }
    case SET_GEN_WEATHER_FETCH:
        cfg->weather_fetch = !cfg->weather_fetch;
        chg |= SETTINGS_CHG_CONFIG;
        break;
    case SET_LLM_PROVIDER: {
        const int count = LLM_PROVIDER_CLAUDE + 1;
        int p = ((int)cfg->llm.provider + (dir >= 0 ? 1 : -1) + count) % count;
        cfg->llm.provider = (enum spiral_llm_provider)p;
        chg |= SETTINGS_CHG_CONFIG | SETTINGS_CHG_LLM;
        break;
    }
    case SET_LLM_TIMEOUT_MS: {
        int next = cfg->llm.timeout_ms + (dir >= 0 ? 250 : -250);
        if (next < 200) next = 200;
        if (next > 60000) next = 60000;
        if (next != cfg->llm.timeout_ms) {
            cfg->llm.timeout_ms = next;
            chg |= SETTINGS_CHG_CONFIG | SETTINGS_CHG_LLM;
        }
        break;
    }
    case SET_LLM_SYNC_INTERVAL: {
        int next = cfg->llm.sync_interval_sec + (dir >= 0 ? 15 : -15);
        if (next < 0) next = 0;
        if (next > 86400) next = 86400;
        if (next != cfg->llm.sync_interval_sec) {
            cfg->llm.sync_interval_sec = next;
            chg |= SETTINGS_CHG_CONFIG | SETTINGS_CHG_LLM;
        }
        break;
    }
    case SET_LLM_BLEND_WEIGHT: {
        double next = round((cfg->llm.blend_weight + (dir >= 0 ? 0.05 : -0.05)) * 100.0) / 100.0;
        if (next < 0.0) next = 0.0;
        if (next > 1.0) next = 1.0;
        if (fabs(next - cfg->llm.blend_weight) > 1e-6) {
            cfg->llm.blend_weight = next;
            chg |= SETTINGS_CHG_CONFIG | SETTINGS_CHG_LLM;
        }
        break;
    }
    case SET_WIDGET_ENABLED:
        if (w) {
            w->enabled = !w->enabled;
            chg |= SETTINGS_CHG_CONFIG | SETTINGS_CHG_WIDGETS;
        }
        break;
    case SET_THEME_WALLPAPER:
        return spiral_settings_begin_edit(s, cfg, item_idx);
    case SET_WIDGET_KIND:
        if (w) {
            w->kind = (enum spiral_widget_kind)next_widget_kind((int)w->kind, dir >= 0 ? 1 : -1);
            chg |= SETTINGS_CHG_CONFIG | SETTINGS_CHG_WIDGETS;
        }
        break;
    default:
        return SETTINGS_CHG_NONE;
    }

    if (chg) {
        chg = maybe_autosave(s, cfg, chg);
        spiral_settings_rebuild(s, cfg);
    }
    return chg;
}

unsigned spiral_settings_back(struct spiral_settings *s, const struct spiral_config *cfg) {
    if (!s || !cfg) return SETTINGS_CHG_NONE;
    if (s->editing) {
        spiral_settings_cancel_edit(s);
        return SETTINGS_CHG_NONE;
    }
    if (s->search_active || s->search_query[0] != '\0') {
        spiral_settings_clear_search(s, cfg);
        return SETTINGS_CHG_NONE;
    }
    if (s->view == SVIEW_WIDGET_DETAIL) {
        int prev_w = s->selected_widget_idx;
        spiral_settings_set_view(s, cfg, SVIEW_WIDGETS, -1);
        for (int r = 0; r < s->cell_count; r++) {
            if (s->cells[r].kind == SCELL_WIDGET && s->cells[r].value == prev_w) {
                s->selected_rank = r;
                break;
            }
        }
        return SETTINGS_CHG_NONE;
    }
    if (s->view != SVIEW_ROOT) {
        enum spiral_settings_view prev_view = s->view;
        spiral_settings_set_view(s, cfg, SVIEW_ROOT, -1);
        for (int r = 0; r < s->cell_count; r++) {
            if (s->cells[r].kind == SCELL_CATEGORY && s->cells[r].value == (int)prev_view) {
                s->selected_rank = r;
                break;
            }
        }
        return SETTINGS_CHG_NONE;
    }
    return SETTINGS_CHG_CLOSE;
}

static unsigned run_action(struct spiral_settings *s,
                           struct spiral_config *cfg,
                           enum spiral_settings_action act) {
    switch (act) {
    case SACT_SAVE:
        return spiral_settings_save(s, cfg);
    case SACT_ADD_WIDGET: {
        char new_id[SPIRAL_STR_SMALL] = "";
        if (!spiral_config_add_custom_widget(cfg, new_id, sizeof(new_id))) {
            set_status(s, "Widget limit reached", true);
            build_cells(s, cfg);
            return SETTINGS_CHG_NONE;
        }
        int new_idx = (int)cfg->widget_count - 1;
        unsigned chg = maybe_autosave(s, cfg, SETTINGS_CHG_CONFIG | SETTINGS_CHG_WIDGETS);
        s->search_active = false;
        s->search_query[0] = '\0';
        s->search_len = 0;
        s->view = SVIEW_WIDGET_DETAIL;
        s->selected_widget_idx = new_idx;
        s->selected_rank = 0;
        if (!s->status_is_error) {
            char msg[SPIRAL_STR_MED];
            snprintf(msg, sizeof(msg), "Added %s", new_id);
            set_status(s, msg, false);
        }
        spiral_settings_rebuild(s, cfg);
        return chg;
    }
    case SACT_RESET_ALL:
        return spiral_settings_reset_all(s, cfg);
    case SACT_BACK:
        return spiral_settings_back(s, cfg);
    case SACT_HOME:
        return SETTINGS_CHG_CLOSE;
    }
    return SETTINGS_CHG_NONE;
}

static unsigned activate_item(struct spiral_settings *s,
                              struct spiral_config *cfg,
                              int item_idx) {
    if (item_idx < 0 || (size_t)item_idx >= s->item_count) return SETTINGS_CHG_NONE;
    const struct spiral_setting_item *it = &s->items[item_idx];
    if (it->readonly) {
        set_status(s, "Read-only path", false);
        build_cells(s, cfg);
        return SETTINGS_CHG_NONE;
    }

    if (it->field == SET_THEME_WALLPAPER) {
        return SETTINGS_CHG_PICK_WALLPAPER;
    }

    switch (it->type) {
    case SETTING_BOOL:
    case SETTING_ENUM:
        return step_item(s, cfg, item_idx, +1);
    case SETTING_STRING:
    case SETTING_COLOR:
    case SETTING_INT:
    case SETTING_DOUBLE:
        return spiral_settings_begin_edit(s, cfg, item_idx);
    case SETTING_ACTION:
        break;
    }

    switch (it->field) {
    case SET_THEME_RESET:
        return apply_theme_reset(s, cfg);
    case SET_LLM_SYNC_NOW:
        set_status(s, "LLM sync queued", false);
        build_cells(s, cfg);
        return SETTINGS_CHG_SYNC_NOW;
    case SET_WIDGET_REMOVE: {
        if (it->widget_idx < 0 || (size_t)it->widget_idx >= cfg->widget_count) {
            return SETTINGS_CHG_NONE;
        }
        char rem_id[SPIRAL_STR_SMALL];
        safe_copy(rem_id, sizeof(rem_id), cfg->widgets[it->widget_idx].id);
        if (!spiral_config_remove_widget(cfg, (size_t)it->widget_idx)) {
            set_status(s, "Built-in tile", true);
            build_cells(s, cfg);
            return SETTINGS_CHG_NONE;
        }
        safe_copy(s->removed_widget_id, sizeof(s->removed_widget_id), rem_id);
        s->view = SVIEW_WIDGETS;
        s->selected_widget_idx = -1;
        s->selected_rank = 0;
        unsigned chg = maybe_autosave(s, cfg, SETTINGS_CHG_CONFIG | SETTINGS_CHG_WIDGETS);
        if (!s->status_is_error) {
            char msg[SPIRAL_STR_MED];
            snprintf(msg, sizeof(msg), "Removed %s", rem_id);
            set_status(s, msg, false);
        }
        spiral_settings_rebuild(s, cfg);
        return chg;
    }
    default:
        return SETTINGS_CHG_NONE;
    }
}

unsigned spiral_settings_activate_rank(struct spiral_settings *s,
                                       struct spiral_config *cfg,
                                       int rank) {
    if (!s || !cfg || rank < 0 || rank >= s->cell_count) return SETTINGS_CHG_NONE;
    s->selected_rank = rank;
    struct spiral_settings_cell cell = s->cells[rank];

    switch (cell.kind) {
    case SCELL_HUB:
        spiral_settings_begin_search(s);
        return SETTINGS_CHG_NONE;
    case SCELL_CATEGORY:
        spiral_settings_set_view(s, cfg, (enum spiral_settings_view)cell.value, -1);
        return SETTINGS_CHG_NONE;
    case SCELL_WIDGET:
        spiral_settings_set_view(s, cfg, SVIEW_WIDGET_DETAIL, cell.value);
        return SETTINGS_CHG_NONE;
    case SCELL_ACTION:
        return run_action(s, cfg, (enum spiral_settings_action)cell.value);
    case SCELL_SETTING:
        return activate_item(s, cfg, cell.value);
    }
    return SETTINGS_CHG_NONE;
}

unsigned spiral_settings_step_rank(struct spiral_settings *s,
                                   struct spiral_config *cfg,
                                   int rank,
                                   int dir) {
    if (!s || !cfg || rank < 0 || rank >= s->cell_count) return SETTINGS_CHG_NONE;
    if (s->cells[rank].kind != SCELL_SETTING) return SETTINGS_CHG_NONE;
    s->selected_rank = rank;
    return step_item(s, cfg, s->cells[rank].value, dir);
}

unsigned spiral_settings_begin_edit(struct spiral_settings *s,
                                    const struct spiral_config *cfg,
                                    int item_idx) {
    if (!s || !cfg || item_idx < 0 || (size_t)item_idx >= s->item_count) return SETTINGS_CHG_NONE;
    const struct spiral_setting_item *it = &s->items[item_idx];
    if (it->readonly) return SETTINGS_CHG_NONE;
    s->search_active = false;
    s->editing = true;
    s->edit_item_idx = item_idx;
    format_raw_edit_value(it, cfg, s->edit_buf, sizeof(s->edit_buf));
    s->edit_len = strlen(s->edit_buf);
    set_status(s, "", false);
    return SETTINGS_CHG_NONE;
}

unsigned spiral_settings_step_edit(struct spiral_settings *s,
                                   const struct spiral_config *cfg,
                                   int dir) {
    if (!s || !cfg || !s->editing) return SETTINGS_CHG_NONE;
    int idx = s->edit_item_idx;
    if (idx < 0 || (size_t)idx >= s->item_count) return SETTINGS_CHG_NONE;
    const struct spiral_setting_item *it = &s->items[idx];
    switch (it->field) {
    case SET_GEN_MAX_CELLS: {
        int cur = atoi(s->edit_buf);
        if (cur <= 0) cur = cfg->max_cells;
        int next = spiral_step_max_cells(cur, dir);
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", next);
        s->edit_len = strlen(s->edit_buf);
        set_status(s, "", false);
        break;
    }
    case SET_GEN_CELL_SIZE: {
        int cur = (strcasecmp(s->edit_buf, "auto") == 0) ? 0 : atoi(s->edit_buf);
        int next = spiral_next_cell_size_preset(cur, dir);
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", next);
        s->edit_len = strlen(s->edit_buf);
        set_status(s, "", false);
        break;
    }
    case SET_GEN_CELL_GAP: {
        int cur = (strcasecmp(s->edit_buf, "auto") == 0 || !s->edit_buf[0]) ? -1 : atoi(s->edit_buf);
        int next = (dir >= 0) ? ((cur < 0) ? 0 : cur + 2) : ((cur <= 0) ? -1 : cur - 2);
        next = spiral_normalize_cell_gap(next);
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", next);
        s->edit_len = strlen(s->edit_buf);
        set_status(s, "", false);
        break;
    }
    case SET_GEN_AUTO_ADD_MIN_USES: {
        int next = atoi(s->edit_buf) + (dir >= 0 ? 1 : -1);
        if (next < 1) next = 1;
        if (next > 20) next = 20;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", next);
        s->edit_len = strlen(s->edit_buf);
        set_status(s, "", false);
        break;
    }
    case SET_GEN_SCALE: {
        double v = step_scale(atof(s->edit_buf), dir);
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%.2f", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_GEN_SCREEN_OFF:
    case SET_GEN_LOCK_AFTER: {
        int v = spiral_normalize_lock_after(atoi(s->edit_buf) + (dir >= 0 ? 5 : -5));
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_GEN_CELL_SHRINK: {
        double v = round((atof(s->edit_buf) + (dir >= 0 ? 0.01 : -0.01)) * 100.0) / 100.0;
        v = spiral_normalize_cell_shrink(v);
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%.2f", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_THEME_OPACITY: {
        double v = round((atof(s->edit_buf) + (dir >= 0 ? 0.05 : -0.05)) * 100.0) / 100.0;
        if (v < 0.20) v = 0.20;
        if (v > 1.00) v = 1.00;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%.2f", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_THEME_BLUR: {
        int v = atoi(s->edit_buf) + (dir >= 0 ? 2 : -2);
        if (v < 0) v = 0;
        if (v > 40) v = 40;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_LLM_TIMEOUT_MS: {
        int v = atoi(s->edit_buf) + (dir >= 0 ? 250 : -250);
        if (v < 200) v = 200;
        if (v > 60000) v = 60000;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_LLM_SYNC_INTERVAL: {
        int v = atoi(s->edit_buf) + (dir >= 0 ? 15 : -15);
        if (v < 0) v = 0;
        if (v > 86400) v = 86400;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%d", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_LLM_BLEND_WEIGHT: {
        double v = round((atof(s->edit_buf) + (dir >= 0 ? 0.05 : -0.05)) * 100.0) / 100.0;
        if (v < 0.0) v = 0.0;
        if (v > 1.0) v = 1.0;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%.2f", v);
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_INPUT_SENSITIVITY: {
        double v = round((atof(s->edit_buf) + (dir >= 0 ? 0.1 : -0.1)) * 100.0) / 100.0;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%.2f", spiral_normalize_sensitivity(v));
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    case SET_INPUT_SCROLL_FACTOR:
    case SET_INPUT_TOUCHPAD_SCROLL_FACTOR: {
        double v = round((atof(s->edit_buf) + (dir >= 0 ? 0.1 : -0.1)) * 100.0) / 100.0;
        snprintf(s->edit_buf, sizeof(s->edit_buf), "%.2f", spiral_normalize_scroll_factor(v));
        s->edit_len = strlen(s->edit_buf);
        break;
    }
    default:
        break;
    }
    return SETTINGS_CHG_NONE;
}

void spiral_settings_cancel_edit(struct spiral_settings *s) {
    if (!s) return;
    s->editing = false;
    s->edit_item_idx = -1;
    s->edit_buf[0] = '\0';
    s->edit_len = 0;
    set_status(s, "", false);
}

void spiral_settings_edit_append(struct spiral_settings *s, const char *utf8) {
    if (!s || !s->editing || !utf8 || !utf8[0]) return;
    size_t add = strlen(utf8);
    if (s->edit_len + add >= sizeof(s->edit_buf)) return;
    memcpy(s->edit_buf + s->edit_len, utf8, add + 1);
    s->edit_len += add;
    set_status(s, "", false);
}

void spiral_settings_edit_backspace(struct spiral_settings *s) {
    if (!s || !s->editing || s->edit_len == 0) return;
    utf8_pop(s->edit_buf, &s->edit_len);
    set_status(s, "", false);
}

static bool normalize_color_input(const char *raw, char *out, size_t cap) {
    if (!raw || !out || cap < 10) return false;
    while (*raw && isspace((unsigned char)*raw)) raw++;
    char tmp[32];
    if (raw[0] == '#') snprintf(tmp, sizeof(tmp), "%s", raw);
    else snprintf(tmp, sizeof(tmp), "#%s", raw);
    size_t len = strlen(tmp);
    while (len > 0 && isspace((unsigned char)tmp[len - 1])) tmp[--len] = '\0';
    if (!spiral_is_valid_hex_color(tmp)) return false;
    for (size_t i = 0; i < len; i++) tmp[i] = (char)tolower((unsigned char)tmp[i]);
    safe_copy(out, cap, tmp);
    return true;
}

unsigned spiral_settings_commit_edit(struct spiral_settings *s,
                                     struct spiral_config *cfg) {
    if (!s || !cfg || !s->editing) return SETTINGS_CHG_NONE;
    int item_idx = s->edit_item_idx;
    if (item_idx < 0 || (size_t)item_idx >= s->item_count) {
        spiral_settings_cancel_edit(s);
        return SETTINGS_CHG_NONE;
    }
    const struct spiral_setting_item *it = &s->items[item_idx];
    const char *val = s->edit_buf;
    unsigned chg = SETTINGS_CHG_CONFIG;

    struct spiral_widget_def *w = NULL;
    if (it->widget_idx >= 0 && (size_t)it->widget_idx < cfg->widget_count) {
        w = &cfg->widgets[it->widget_idx];
    }

    char hex[16];
    if (it->type == SETTING_COLOR) {
        if (!normalize_color_input(val, hex, sizeof(hex))) {
            set_status(s, "Use #RRGGBB", true);
            return SETTINGS_CHG_NONE;
        }
        val = hex;
    }

    switch (it->field) {
    case SET_GEN_MAX_CELLS: {
        char *end = NULL;
        long count = strtol(val, &end, 10);
        if (end == val || count < 1) { set_status(s, "Range 1–81 (9, 25, 49, 81)", true); return SETTINGS_CHG_NONE; }
        cfg->max_cells = spiral_normalize_max_cells((int)count);
        break;
    }
    case SET_GEN_CELL_SIZE: {
        while (*val && isspace((unsigned char)*val)) val++;
        if (*val == '\0' || strcasecmp(val, "auto") == 0) {
            cfg->cell_size = 0;
        } else {
            char *end = NULL;
            long px = strtol(val, &end, 10);
            if (end == val) { set_status(s, "0/auto or 48–512", true); return SETTINGS_CHG_NONE; }
            cfg->cell_size = spiral_normalize_cell_size((int)px);
        }
        break;
    }
    case SET_GEN_CELL_GAP: {
        while (*val && isspace((unsigned char)*val)) val++;
        if (*val == '\0' || strcasecmp(val, "auto") == 0) {
            cfg->cell_gap = -1;
        } else {
            char *end = NULL;
            long px = strtol(val, &end, 10);
            if (end == val) { set_status(s, "auto or 0–64", true); return SETTINGS_CHG_NONE; }
            cfg->cell_gap = spiral_normalize_cell_gap((int)px);
        }
        break;
    }
    case SET_GEN_AUTO_ADD_MIN_USES: {
        char *end = NULL;
        long v = strtol(val, &end, 10);
        if (end == val || v < 1 || v > 20) {
            set_status(s, "Use 1–20", true);
            return SETTINGS_CHG_NONE;
        }
        cfg->auto_add_min_uses = (int)v;
        break;
    }
    case SET_GEN_CELL_SHRINK: {
        char *end = NULL;
        double v = strtod(val, &end);
        if (end == val) { set_status(s, "Use 0.00–0.10", true); return SETTINGS_CHG_NONE; }
        cfg->cell_shrink = spiral_normalize_cell_shrink(v);
        break;
    }
    case SET_GEN_SCALE: {
        char *end = NULL;
        double v = strtod(val, &end);
        if (strcasecmp(val, "auto") == 0) v = 0.0;
        else if (end == val || (v != 0.0 && (v < 0.5 || v > 3.0))) {
            set_status(s, "Use auto or 0.5–3", true);
            return SETTINGS_CHG_NONE;
        }
        cfg->scale = spiral_normalize_scale(v);
        break;
    }
    case SET_GEN_LOCK_AFTER: {
        char *end = NULL;
        long v = strtol(val, &end, 10);
        if (end == val || v < 0 || v > 240) {
            set_status(s, "Use 0–240", true);
            return SETTINGS_CHG_NONE;
        }
        cfg->lock_after_min = (int)v;
        break;
    }
    case SET_GEN_SCREEN_OFF: {
        char *end = NULL;
        long v = strtol(val, &end, 10);
        if (end == val || v < 0 || v > 240) {
            set_status(s, "Use 0–240", true);
            return SETTINGS_CHG_NONE;
        }
        cfg->screen_off_min = (int)v;
        break;
    }
    /* Not typed in Settings; confirmed AI actions set them through here. */
    case SET_GEN_SHOW_NUMBERS: cfg->show_numbers = !strcmp(val, "true"); break;
    case SET_GEN_VIM_KEYS:     cfg->vim_keys = !strcmp(val, "true"); break;
    case SET_THEME_CELL_SHAPE: cfg->theme.cell_shape = spiral_cell_shape_from_str(val); break;
    case SET_GEN_FONT_FAMILY:        safe_copy(cfg->font_family, sizeof(cfg->font_family), val); break;
    case SET_GEN_WEATHER_LOCATION:   safe_copy(cfg->weather_location, sizeof(cfg->weather_location), val); break;
    case SET_GEN_NOTES_PATH:         safe_copy(cfg->notes_path, sizeof(cfg->notes_path), val); break;
    case SET_GEN_BOOKMARKS_PATH:     safe_copy(cfg->bookmarks_path, sizeof(cfg->bookmarks_path), val); break;
    case SET_GEN_STATE_PATH:         safe_copy(cfg->state_path, sizeof(cfg->state_path), val); break;
    case SET_GEN_EVENTS_PATH:        safe_copy(cfg->events_path, sizeof(cfg->events_path), val); break;
    case SET_GEN_WEATHER_CACHE_PATH: safe_copy(cfg->weather_cache_path, sizeof(cfg->weather_cache_path), val); break;

    case SET_LLM_ENDPOINT:
        if (*val && (strlen(val) >= sizeof(cfg->llm.endpoint) || !spiral_llm_endpoint_allowed(val))) {
            set_status(s, "Use HTTPS or local HTTP", true);
            return SETTINGS_CHG_NONE;
        }
        if (strcmp(cfg->llm.endpoint, val)) cfg->llm.api_key[0] = '\0';
        safe_copy(cfg->llm.endpoint, sizeof(cfg->llm.endpoint), val);
        chg |= SETTINGS_CHG_LLM;
        break;
    case SET_LLM_MODEL:
        if (cfg->llm.provider == LLM_PROVIDER_CODEX) {
            safe_copy(cfg->llm.codex_model, sizeof(cfg->llm.codex_model), val);
        } else if (cfg->llm.provider == LLM_PROVIDER_PI) {
            safe_copy(cfg->llm.pi_model, sizeof(cfg->llm.pi_model), val);
        } else if (cfg->llm.provider == LLM_PROVIDER_CLAUDE) {
            safe_copy(cfg->llm.claude_model, sizeof(cfg->llm.claude_model), val);
        } else {
            safe_copy(cfg->llm.model, sizeof(cfg->llm.model), val);
        }
        chg |= SETTINGS_CHG_LLM;
        break;
    case SET_LLM_API_KEY:
        if (strlen(val) >= sizeof(cfg->llm.api_key) || strpbrk(val, "\r\n")) {
            set_status(s, "Invalid key or too long", true);
            return SETTINGS_CHG_NONE;
        }
        safe_copy(cfg->llm.api_key, sizeof(cfg->llm.api_key), val);
        chg |= SETTINGS_CHG_LLM;
        break;
    case SET_LLM_TIMEOUT_MS: {
        char *end = NULL;
        long v = strtol(val, &end, 10);
        if (end == val) { set_status(s, "Enter ms", true); return SETTINGS_CHG_NONE; }
        if (v < 200) v = 200;
        if (v > 60000) v = 60000;
        cfg->llm.timeout_ms = (int)v;
        chg |= SETTINGS_CHG_LLM;
        break;
    }
    case SET_LLM_SYNC_INTERVAL: {
        char *end = NULL;
        long v = strtol(val, &end, 10);
        if (end == val) { set_status(s, "Enter seconds", true); return SETTINGS_CHG_NONE; }
        if (v < 0) v = 0;
        if (v > 86400) v = 86400;
        cfg->llm.sync_interval_sec = (int)v;
        chg |= SETTINGS_CHG_LLM;
        break;
    }
    case SET_LLM_BLEND_WEIGHT: {
        char *end = NULL;
        double v = strtod(val, &end);
        if (end == val) { set_status(s, "Use 0.0–1.0", true); return SETTINGS_CHG_NONE; }
        if (v < 0.0) v = 0.0;
        if (v > 1.0) v = 1.0;
        cfg->llm.blend_weight = v;
        chg |= SETTINGS_CHG_LLM;
        break;
    }

    case SET_THEME_BG:               safe_copy(cfg->theme.bg_hex, sizeof(cfg->theme.bg_hex), val); break;
    case SET_THEME_SURFACE:          safe_copy(cfg->theme.surface_hex, sizeof(cfg->theme.surface_hex), val); break;
    case SET_THEME_SURFACE_HOVER:    safe_copy(cfg->theme.surface_hover_hex, sizeof(cfg->theme.surface_hover_hex), val); break;
    case SET_THEME_BORDER:           safe_copy(cfg->theme.border_hex, sizeof(cfg->theme.border_hex), val); break;
    case SET_THEME_ACCENT:           safe_copy(cfg->theme.accent_hex, sizeof(cfg->theme.accent_hex), val); break;
    case SET_THEME_TEXT:             safe_copy(cfg->theme.text_hex, sizeof(cfg->theme.text_hex), val); break;
    case SET_THEME_MUTED:            safe_copy(cfg->theme.muted_hex, sizeof(cfg->theme.muted_hex), val); break;
    case SET_THEME_OK:               safe_copy(cfg->theme.ok_hex, sizeof(cfg->theme.ok_hex), val); break;
    case SET_THEME_WARN:             safe_copy(cfg->theme.warn_hex, sizeof(cfg->theme.warn_hex), val); break;
    case SET_THEME_WALLPAPER:        safe_copy(cfg->theme.wallpaper_path, sizeof(cfg->theme.wallpaper_path), val); break;
    case SET_THEME_OPACITY: {
        char *end = NULL;
        double v = strtod(val, &end);
        if (end == val) { set_status(s, "Use 0.20–1.00", true); return SETTINGS_CHG_NONE; }
        if (v < 0.20) v = 0.20;
        if (v > 1.00) v = 1.00;
        cfg->theme.opacity = v;
        break;
    }
    case SET_THEME_BLUR: {
        char *end = NULL;
        long v = strtol(val, &end, 10);
        if (end == val) { set_status(s, "Use 0–40", true); return SETTINGS_CHG_NONE; }
        if (v < 0) v = 0;
        if (v > 40) v = 40;
        cfg->theme.blur = (int)v;
        break;
    }

    case SET_INPUT_SENSITIVITY: {
        char *end = NULL;
        double v = strtod(val, &end);
        if (end == val) { set_status(s, "Use -1.00–1.00", true); return SETTINGS_CHG_NONE; }
        cfg->input.sensitivity = spiral_normalize_sensitivity(v);
        break;
    }
    case SET_INPUT_SCROLL_FACTOR:
    case SET_INPUT_TOUCHPAD_SCROLL_FACTOR: {
        char *end = NULL;
        double v = strtod(val, &end);
        if (end == val) { set_status(s, "Use 0.1–10", true); return SETTINGS_CHG_NONE; }
        v = spiral_normalize_scroll_factor(v);
        if (it->field == SET_INPUT_SCROLL_FACTOR) cfg->input.scroll_factor = v;
        else cfg->input.touchpad_scroll_factor = v;
        break;
    }

    case SET_WIDGET_TITLE:
        if (w) { safe_copy(w->title, sizeof(w->title), val); chg |= SETTINGS_CHG_WIDGETS; }
        break;
    case SET_WIDGET_ICON:
        if (w) safe_copy(w->icon, sizeof(w->icon), val);
        break;
    case SET_WIDGET_APP_CMD:
        if (w) safe_copy(w->app_cmd, sizeof(w->app_cmd), val);
        break;
    case SET_WIDGET_APP_ID:
        if (w) safe_copy(w->app_id, sizeof(w->app_id), val);
        break;
    case SET_WIDGET_ACCENT:
        if (w) safe_copy(w->accent_hex, sizeof(w->accent_hex), val);
        break;
    case SET_WIDGET_CUSTOM_CMD:
        if (w) safe_copy(w->custom_cmd, sizeof(w->custom_cmd), val);
        break;
    default:
        spiral_settings_cancel_edit(s);
        return SETTINGS_CHG_NONE;
    }

    spiral_settings_cancel_edit(s);
    chg = maybe_autosave(s, cfg, chg);
    spiral_settings_rebuild(s, cfg);
    return chg;
}

static enum spiral_ds_icon icon_for_settings_cell(const struct spiral_settings *st,
                                                  const struct spiral_settings_cell *cell) {
    if (cell->widget_kind >= 0) {
        return spiral_ds_icon_for_widget((enum spiral_widget_kind)cell->widget_kind);
    }
    switch (cell->kind) {
    case SCELL_HUB:
        if (st->search_query[0]) return DS_ICON_SEARCH;
        if (cell->value == SVIEW_LLM) return DS_ICON_AI;
        if (cell->value == SVIEW_THEME) return DS_ICON_PALETTE;
        if (cell->value == SVIEW_WIDGETS) return DS_ICON_LAUNCHER;
        if (cell->value == SVIEW_INPUT) return DS_ICON_MOUSE;
        return DS_ICON_SETTINGS;
    case SCELL_CATEGORY:
        if (cell->value == SVIEW_LLM) return DS_ICON_AI;
        if (cell->value == SVIEW_THEME) return DS_ICON_PALETTE;
        if (cell->value == SVIEW_WIDGETS) return DS_ICON_LAUNCHER;
        if (cell->value == SVIEW_INPUT) return DS_ICON_MOUSE;
        return DS_ICON_SETTINGS;
    case SCELL_ACTION:
        if (cell->value == SACT_SAVE) return DS_ICON_CHECK;
        if (cell->value == SACT_ADD_WIDGET) return DS_ICON_PLUS;
        if (cell->value == SACT_RESET_ALL) return DS_ICON_REFRESH;
        return DS_ICON_BACK;
    case SCELL_SETTING: {
        const struct spiral_setting_item *it = &st->items[cell->value];
        if (it->type == SETTING_COLOR) return DS_ICON_PALETTE;
        switch (it->field) {
        case SET_GEN_MAX_CELLS:          return DS_ICON_LAUNCHER;
        case SET_GEN_CELL_SIZE:          return DS_ICON_RESIZE;
        case SET_GEN_CELL_GAP:           return DS_ICON_RESIZE;
        case SET_GEN_CELL_SHRINK:        return DS_ICON_RESIZE;
        case SET_GEN_AUTO_ADD_APPS:      return DS_ICON_LAUNCHER;
        case SET_GEN_SAVE_NOTIFICATIONS: return DS_ICON_BELL;
        case SET_GEN_AUTO_ADD_MIN_USES:  return DS_ICON_LAUNCHER;
        case SET_THEME_WALLPAPER:        return DS_ICON_FILES;
        case SET_GEN_SCALE:              return DS_ICON_RESIZE;
        case SET_GEN_LOCK_AFTER:         return DS_ICON_LOCK;
        case SET_GEN_SCREEN_OFF:         return DS_ICON_SUSPEND;
        case SET_THEME_CELL_SHAPE:       return DS_ICON_CUSTOM;
        case SET_THEME_OPACITY:          return DS_ICON_PALETTE;
        case SET_THEME_BLUR:             return DS_ICON_PALETTE;
        case SET_GEN_WEATHER_FETCH:
        case SET_GEN_WEATHER_LOCATION:
        case SET_GEN_WEATHER_CACHE_PATH: return DS_ICON_WEATHER;
        case SET_GEN_NOTES_PATH:         return DS_ICON_NOTES;
        case SET_GEN_BOOKMARKS_PATH:     return DS_ICON_WEB;
        case SET_GEN_STATE_PATH:
        case SET_GEN_EVENTS_PATH:
        case SET_GEN_CONFIG_PATH:        return DS_ICON_FILES;
        case SET_LLM_SYNC_NOW:
        case SET_THEME_RESET:            return DS_ICON_REFRESH;
        case SET_WIDGET_REMOVE:          return DS_ICON_CLOSE;
        case SET_WIDGET_APP_CMD:
        case SET_WIDGET_CUSTOM_CMD:      return DS_ICON_TERMINAL;
        default:
            if (it->view == SVIEW_INPUT) return DS_ICON_MOUSE;
            return (it->view == SVIEW_LLM) ? DS_ICON_AI : DS_ICON_SETTINGS;
        }
    }
    default:
        return DS_ICON_SETTINGS;
    }
}

void spiral_settings_build_screen(const struct spiral_settings *st,
                                  const struct spiral_config *cfg,
                                  struct spiral_screen_spec *out) {
    if (!st || !cfg || !out) return;
    memset(out, 0, sizeof(*out));
    out->tile_count = st->cell_count;
    out->selected_rank = st->selected_rank;
    out->active_is_keyboard = st->active_is_keyboard;

    for (int r = 0; r < st->cell_count && r < SPIRAL_MAX_CELLS; r++) {
        const struct spiral_settings_cell *c = &st->cells[r];
        struct spiral_tile_spec *t = &out->tiles[r];
        t->icon = icon_for_settings_cell(st, c);
        safe_copy(t->title, sizeof(t->title), c->title);
        safe_copy(t->subline, sizeof(t->subline), c->subline);
        safe_copy(t->accent_hex, sizeof(t->accent_hex), c->accent_hex);
        t->meter = -1.0;
        t->has_dot = c->has_dot;
        t->dot_ok = c->dot_ok;
        t->is_color = c->is_color;
        t->is_path = c->is_path;
        t->is_danger = c->is_danger;
        t->muted = c->muted_tile;
    }

    if (st->search_active) {
        out->has_center_input = true;
        out->center_input.icon = DS_ICON_SEARCH;
        safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "Search");
        out->center_input.text = st->search_query;
        out->center_input.placeholder = "Type here…";
        if (!st->search_query[0]) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "Type to hide mismatches");
        } else if (st->match_count == 0) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "No matches · Esc clear");
        } else {
            snprintf(out->center_input.hint, sizeof(out->center_input.hint),
                     "%zu match%s · Enter", st->match_count, st->match_count == 1 ? "" : "es");
        }
    } else if (st->editing && st->edit_item_idx >= 0 && (size_t)st->edit_item_idx < st->item_count) {
        const struct spiral_setting_item *it = &st->items[st->edit_item_idx];
        int er = spiral_settings_rank_for_item(st, st->edit_item_idx);
        out->has_center_input = true;
        out->center_input.icon = (er >= 0 && er < st->cell_count)
                                 ? out->tiles[er].icon : DS_ICON_SETTINGS;
        safe_copy(out->center_input.heading, sizeof(out->center_input.heading), it->label);
        out->center_input.text = it->secret && st->edit_len ? "••••••••" : st->edit_buf;
        out->center_input.placeholder = (it->field == SET_GEN_CELL_SIZE) ? "0 = Auto" :
                                        (it->field == SET_GEN_CELL_GAP) ? "auto or 0-64" :
                                        (it->type == SETTING_COLOR) ? "#RRGGBB" : "Type value…";
        out->center_input.swatch_hex = (it->type == SETTING_COLOR) ? st->edit_buf : NULL;
        out->center_input.hint_is_error = st->status_is_error && st->status_msg[0];
        if (out->center_input.hint_is_error) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), st->status_msg);
        } else if (it->field == SET_GEN_CELL_SIZE) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "←/→ presets · 0=Auto");
        } else if (it->field == SET_GEN_CELL_GAP) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "←/→ step · -1=Auto");
        } else if (it->field == SET_GEN_MAX_CELLS || it->type == SETTING_INT || it->type == SETTING_DOUBLE) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "←/→ step · Enter apply");
        } else {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "Enter to apply · Esc");
        }
        /* Keep focus ring visible on the tile being edited too */
        if (er > 0) out->selected_rank = er;
    }
}

int spiral_settings_item_at_rank(const struct spiral_settings *s, int rank) {
    if (!s || rank < 0 || rank >= s->cell_count) return -1;
    if (s->cells[rank].kind != SCELL_SETTING) return -1;
    return s->cells[rank].value;
}

int spiral_settings_rank_for_item(const struct spiral_settings *s, int item_idx) {
    if (!s || item_idx < 0) return -1;
    for (int r = 0; r < s->cell_count; r++) {
        if (s->cells[r].kind == SCELL_SETTING && s->cells[r].value == item_idx) return r;
    }
    return -1;
}
