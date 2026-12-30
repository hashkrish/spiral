#define _GNU_SOURCE
#include "spiral_config.h"
#include "spiral_apps.h"
#include <fcntl.h>
#include <pwd.h>
#include "spiral_layout.h"

#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static bool parse_bool(const char *s, bool fallback) {
    if (!s) return fallback;
    if (strcmp(s, "1") == 0 || strcasecmp(s, "true") == 0 || strcasecmp(s, "yes") == 0 || strcasecmp(s, "on") == 0) {
        return true;
    }
    if (strcmp(s, "0") == 0 || strcasecmp(s, "false") == 0 || strcasecmp(s, "no") == 0 || strcasecmp(s, "off") == 0) {
        return false;
    }
    return fallback;
}

static void xdg_path(char *out, size_t cap, const char *env_var,
                     const char *fallback, const char *file) {
    const char *base = getenv(env_var);
    int n;
    if (base && *base == '/') {
        n = snprintf(out, cap, "%s/spiral/%s", base, file);
    } else {
        const char *home = getenv("HOME");
        if (!home || *home != '/') {
            struct passwd *pw = getpwuid(geteuid());
            if (!pw || !pw->pw_dir) { out[0] = '\0'; return; }
            home = pw->pw_dir;
        }
        n = snprintf(out, cap, "%s/%s/spiral/%s", home, fallback, file);
    }
    if (n < 0 || (size_t)n >= cap || strpbrk(out, "\r\n")) out[0] = '\0';
}

void spiral_expand_path(const char *path, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!path || !path[0]) return;
    if (path[0] == '~' && (path[1] == '/' || path[1] == '\0')) {
        const char *home = getenv("HOME");
        if (!home || !home[0]) home = "/";
        snprintf(out, cap, "%s%s", home, path + 1);
        return;
    }
    copy_str(out, cap, path);
}

void spiral_ensure_parent_dir(const char *file_path) {
    if (!file_path || file_path[0] == '\0') return;
    char tmp[SPIRAL_STR_LONG];
    copy_str(tmp, sizeof(tmp), file_path);

    char *slash = strrchr(tmp, '/');
    if (!slash || slash == tmp) return;
    *slash = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0700);
            *p = '/';
        }
    }
    mkdir(tmp, 0700);
}

FILE *spiral_atomic_begin(const char *path, char *tmp, size_t cap) {
    int n = snprintf(tmp, cap, "%s.tmp.XXXXXX", path);
    if (n < 0 || (size_t)n >= cap) return NULL;
    spiral_ensure_parent_dir(path);
    int fd = mkostemp(tmp, O_CLOEXEC);
    if (fd < 0) return NULL;
    FILE *fp = fdopen(fd, "w");
    if (!fp) {
        close(fd);
        unlink(tmp);
    }
    return fp;
}

bool spiral_atomic_commit(FILE *fp, const char *tmp, const char *path) {
    bool ok = !ferror(fp) && fflush(fp) == 0 && fsync(fileno(fp)) == 0;
    if (fclose(fp) != 0) ok = false;
    if (ok && rename(tmp, path) == 0) return true;
    unlink(tmp);
    return false;
}

enum spiral_widget_kind spiral_widget_kind_from_str(const char *s) {
    if (!s) return WIDGET_CUSTOM;
    if (strcasecmp(s, "clock") == 0) return WIDGET_CLOCK;
    if (strcasecmp(s, "system") == 0) return WIDGET_SYSTEM;
    if (strcasecmp(s, "notes") == 0) return WIDGET_NOTES;
    if (strcasecmp(s, "terminal") == 0) return WIDGET_TERMINAL;
    if (strcasecmp(s, "media") == 0) return WIDGET_MEDIA;
    if (strcasecmp(s, "web") == 0) return WIDGET_WEB;
    if (strcasecmp(s, "network") == 0) return WIDGET_NETWORK;
    if (strcasecmp(s, "files") == 0) return WIDGET_FILES;
    if (strcasecmp(s, "launcher") == 0) return WIDGET_LAUNCHER;
    if (strcasecmp(s, "weather") == 0) return WIDGET_WEATHER;
    if (strcasecmp(s, "ai") == 0) return WIDGET_AI;
    if (strcasecmp(s, "settings") == 0) return WIDGET_SETTINGS;
    if (strcasecmp(s, "notifications") == 0) return WIDGET_NOTIFICATIONS;
    return WIDGET_CUSTOM;
}

const char *spiral_widget_kind_to_str(enum spiral_widget_kind kind) {
    switch (kind) {
    case WIDGET_CLOCK: return "clock";
    case WIDGET_SYSTEM: return "system";
    case WIDGET_NOTES: return "notes";
    case WIDGET_TERMINAL: return "terminal";
    case WIDGET_MEDIA: return "media";
    case WIDGET_WEB: return "web";
    case WIDGET_NETWORK: return "network";
    case WIDGET_FILES: return "files";
    case WIDGET_LAUNCHER: return "launcher";
    case WIDGET_WEATHER: return "weather";
    case WIDGET_AI: return "ai";
    case WIDGET_SETTINGS: return "settings";
    case WIDGET_NOTIFICATIONS: return "notifications";
    default: return "custom";
    }
}

enum spiral_llm_provider spiral_llm_provider_from_str(const char *s) {
    if (!s) return LLM_PROVIDER_NONE;
    if (strcasecmp(s, "ollama") == 0) return LLM_PROVIDER_OLLAMA;
    if (strcasecmp(s, "openai") == 0) return LLM_PROVIDER_OPENAI;
    if (strcasecmp(s, "codex") == 0) return LLM_PROVIDER_CODEX;
    if (strcasecmp(s, "pi") == 0) return LLM_PROVIDER_PI;
    if (strcasecmp(s, "claude") == 0) return LLM_PROVIDER_CLAUDE;
    return LLM_PROVIDER_NONE;
}

const char *spiral_llm_provider_to_str(enum spiral_llm_provider p) {
    switch (p) {
    case LLM_PROVIDER_OLLAMA: return "ollama";
    case LLM_PROVIDER_OPENAI: return "openai";
    case LLM_PROVIDER_CODEX: return "codex";
    case LLM_PROVIDER_PI: return "pi";
    case LLM_PROVIDER_CLAUDE: return "claude";
    default: return "none";
    }
}

enum spiral_cell_shape spiral_cell_shape_from_str(const char *s) {
    if (!s) return CELL_SHAPE_ROUNDED;
    if (strcasecmp(s, "square") == 0) return CELL_SHAPE_SQUARE;
    if (strcasecmp(s, "squircle") == 0) return CELL_SHAPE_SQUIRCLE;
    if (strcasecmp(s, "circle") == 0) return CELL_SHAPE_CIRCLE;
    if (strcasecmp(s, "diamond") == 0) return CELL_SHAPE_DIAMOND;
    if (strcasecmp(s, "hexagon") == 0 || strcasecmp(s, "hex") == 0) return CELL_SHAPE_HEXAGON;
    if (strcasecmp(s, "octagon") == 0 || strcasecmp(s, "oct") == 0) return CELL_SHAPE_OCTAGON;
    return CELL_SHAPE_ROUNDED;
}

const char *spiral_cell_shape_to_str(enum spiral_cell_shape shape) {
    switch (shape) {
    case CELL_SHAPE_SQUARE:   return "square";
    case CELL_SHAPE_SQUIRCLE: return "squircle";
    case CELL_SHAPE_CIRCLE:   return "circle";
    case CELL_SHAPE_DIAMOND:  return "diamond";
    case CELL_SHAPE_HEXAGON:  return "hexagon";
    case CELL_SHAPE_OCTAGON:  return "octagon";
    default:                  return "rounded";
    }
}

double spiral_normalize_scale(double scale) {
    if (!(scale > 0.0)) return 0.0;
    return scale < 0.5 ? 0.5 : scale > 3.0 ? 3.0 : scale;
}

int spiral_normalize_lock_after(int minutes) {
    return minutes < 0 ? 0 : minutes > 240 ? 240 : minutes;
}

int spiral_normalize_screen_off(int minutes) {
    return minutes < 0 ? 0 : minutes > 240 ? 240 : minutes;
}

int spiral_screen_off_after(int screen_off_min, bool locked) {
    int min = spiral_normalize_screen_off(screen_off_min);
    if (!min) return 0;
    return locked ? 30 : min * 60;
}

int spiral_normalize_repeat_rate(int rate) {
    return rate < 0 ? 0 : rate > 200 ? 200 : rate;
}

int spiral_normalize_repeat_delay(int delay_ms) {
    return delay_ms < 100 ? 100 : delay_ms > 2000 ? 2000 : delay_ms;
}

double spiral_normalize_sensitivity(double v) {
    if (v != v) return 0.0;
    return v < -1.0 ? -1.0 : v > 1.0 ? 1.0 : v;
}

double spiral_normalize_scroll_factor(double v) {
    if (v != v) return 1.0;
    return v < SPIRAL_SCROLL_FACTOR_MIN ? SPIRAL_SCROLL_FACTOR_MIN
           : v > SPIRAL_SCROLL_FACTOR_MAX ? SPIRAL_SCROLL_FACTOR_MAX : v;
}

enum spiral_accel_profile spiral_accel_profile_from_str(const char *s) {
    if (s && strcasecmp(s, "flat") == 0) return ACCEL_PROFILE_FLAT;
    if (s && strcasecmp(s, "adaptive") == 0) return ACCEL_PROFILE_ADAPTIVE;
    return ACCEL_PROFILE_DEFAULT;
}

const char *spiral_accel_profile_to_str(enum spiral_accel_profile p) {
    return p == ACCEL_PROFILE_FLAT ? "flat" : p == ACCEL_PROFILE_ADAPTIVE ? "adaptive" : "";
}

bool spiral_is_valid_hex_color(const char *hex) {
    if (!hex || !hex[0]) return false;
    const char *p = (hex[0] == '#') ? hex + 1 : hex;
    size_t len = strlen(p);
    if (len != 6 && len != 8) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)p[i])) return false;
    }
    return true;
}

bool spiral_config_is_builtin_widget_id(const char *id) {
    if (!id || !id[0]) return false;
    static const char *const builtins[] = {
        "clock", "system", "notes", "terminal", "media", "web",
        "network", "files", "launcher", "weather", "ai", "settings",
        "notifications"
    };
    for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
        if (strcmp(id, builtins[i]) == 0) return true;
    }
    return false;
}

void spiral_hex_to_rgba(const char *hex, double *r, double *g, double *b, double *a) {
    unsigned int rv = 0, gv = 0, bv = 0, av = 255;
    if (hex) {
        if (hex[0] == '#') hex++;
        size_t len = strlen(hex);
        if (len == 6) {
            sscanf(hex, "%02x%02x%02x", &rv, &gv, &bv);
        } else if (len == 8) {
            sscanf(hex, "%02x%02x%02x%02x", &rv, &gv, &bv, &av);
        }
    }
    if (r) *r = rv / 255.0;
    if (g) *g = gv / 255.0;
    if (b) *b = bv / 255.0;
    if (a) *a = av / 255.0;
}

static bool has_exe(const char *name) {
    const char *path = getenv("PATH");
    if (!path) return false;
    char buf[1024];
    char *copy = strdup(path);
    if (!copy) return false;
    bool found = false;
    char *tok = strtok(copy, ":");
    while (tok) {
        snprintf(buf, sizeof(buf), "%s/%s", tok, name);
        struct stat st;
        if (stat(buf, &st) == 0 && (st.st_mode & S_IXUSR)) {
            found = true;
            break;
        }
        tok = strtok(NULL, ":");
    }
    free(copy);
    return found;
}

static void pick_terminal(char *out, size_t cap, char *app_id_out, size_t id_cap) {
    if (has_exe("foot")) {
        copy_str(out, cap, "foot");
        copy_str(app_id_out, id_cap, "foot");
    } else if (has_exe("alacritty")) {
        copy_str(out, cap, "alacritty");
        copy_str(app_id_out, id_cap, "Alacritty");
    } else if (has_exe("wezterm")) {
        copy_str(out, cap, "wezterm");
        copy_str(app_id_out, id_cap, "org.wezfurlong.wezterm");
    } else if (has_exe("kitty")) {
        copy_str(out, cap, "kitty");
        copy_str(app_id_out, id_cap, "kitty");
    } else {
        copy_str(out, cap, has_exe("xterm") ? "xterm" : "foot");
        copy_str(app_id_out, id_cap, "foot");
    }
}

static void add_default_widget(struct spiral_config *cfg,
                               const char *id,
                               const char *title,
                               const char *icon,
                               enum spiral_widget_kind kind,
                               const char *accent,
                               const char *cmd,
                               const char *app_id) {
    if (cfg->widget_count >= SPIRAL_MAX_WIDGETS) return;
    struct spiral_widget_def *w = &cfg->widgets[cfg->widget_count++];
    memset(w, 0, sizeof(*w));
    copy_str(w->id, sizeof(w->id), id);
    copy_str(w->title, sizeof(w->title), title);
    copy_str(w->icon, sizeof(w->icon), icon);
    copy_str(w->accent_hex, sizeof(w->accent_hex), accent);
    copy_str(w->app_cmd, sizeof(w->app_cmd), cmd);
    copy_str(w->app_id, sizeof(w->app_id), app_id);
    w->app_id[strcspn(w->app_id, "\r\n")] = '\0';
    w->kind = kind;
    w->enabled = true;
}

/* A path is a positional argument, never part of the script. */
static void terminal_script(char *out, size_t cap, const char *term,
                            const char *script, const char *path) {
    char quoted[SPIRAL_STR_LONG * 4 + 8];
    spiral_shell_quote(path, quoted, sizeof(quoted));
    int n = snprintf(out, cap, "%s -e sh -c '%s' spiral %s", term, script, quoted);
    if (!path[0] || n < 0 || (size_t)n >= cap) out[0] = '\0';
}

void spiral_config_init_defaults(struct spiral_config *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->max_cells = 9;
    cfg->cell_size = 0;
    cfg->cell_gap = -1;
    cfg->cell_shrink = 0.04;
    cfg->show_numbers = false;
    cfg->vim_keys = false;
    cfg->save_notifications = true;
    cfg->auto_add_apps = true;
    cfg->auto_add_min_uses = 3;
    cfg->scale = 0.0;
    cfg->lock_after_min = 10;
    cfg->screen_off_min = 15;
    cfg->weather_fetch = false;
    copy_str(cfg->weather_location, sizeof(cfg->weather_location), "");
    copy_str(cfg->font_family, sizeof(cfg->font_family), "Adwaita Sans, Noto Sans, Sans");

    xdg_path(cfg->config_path, sizeof(cfg->config_path), "XDG_CONFIG_HOME", ".config", "spiral.conf");
    xdg_path(cfg->notes_path, sizeof(cfg->notes_path), "XDG_CONFIG_HOME", ".config", "notes.txt");
    xdg_path(cfg->bookmarks_path, sizeof(cfg->bookmarks_path), "XDG_CONFIG_HOME", ".config", "bookmarks.txt");
    xdg_path(cfg->state_path, sizeof(cfg->state_path), "XDG_DATA_HOME", ".local/share", "spiral.db");
    xdg_path(cfg->events_path, sizeof(cfg->events_path), "XDG_DATA_HOME", ".local/share", "events.log");
    xdg_path(cfg->weather_cache_path, sizeof(cfg->weather_cache_path), "XDG_CACHE_HOME", ".cache", "weather.txt");

    cfg->input.repeat_rate = 25;
    cfg->input.repeat_delay = 450;
    cfg->input.sensitivity = 0.0;
    cfg->input.accel_profile = ACCEL_PROFILE_DEFAULT;
    cfg->input.natural_scroll = false;
    cfg->input.left_handed = false;
    cfg->input.scroll_factor = 1.0;
    cfg->input.touchpad_natural_scroll = false;
    cfg->input.tap_to_click = true;
    cfg->input.disable_while_typing = true;
    cfg->input.touchpad_scroll_factor = 1.0;
    cfg->input.clickfinger_behavior = false;

    /* Network ranking requires an explicit provider. */
    cfg->llm.provider = LLM_PROVIDER_NONE;
    copy_str(cfg->llm.endpoint, sizeof(cfg->llm.endpoint), "http://127.0.0.1:11434/api/chat");
    copy_str(cfg->llm.model, sizeof(cfg->llm.model), "qwen2.5:0.5b");
    copy_str(cfg->llm.api_key, sizeof(cfg->llm.api_key), "");
    cfg->llm.timeout_ms = 2500;
    cfg->llm.sync_interval_sec = 0;
    cfg->llm.blend_weight = 0.45;

    /* Refined dark graphite + teal/amber spiral theme */
    copy_str(cfg->theme.bg_hex, sizeof(cfg->theme.bg_hex), "#0e1014");
    copy_str(cfg->theme.surface_hex, sizeof(cfg->theme.surface_hex), "#1a1d23");
    copy_str(cfg->theme.surface_hover_hex, sizeof(cfg->theme.surface_hover_hex), "#23272e");
    copy_str(cfg->theme.border_hex, sizeof(cfg->theme.border_hex), "#30343c");
    copy_str(cfg->theme.accent_hex, sizeof(cfg->theme.accent_hex), "#86efd0");
    copy_str(cfg->theme.text_hex, sizeof(cfg->theme.text_hex), "#f4f5f7");
    copy_str(cfg->theme.muted_hex, sizeof(cfg->theme.muted_hex), "#a5abb6");
    copy_str(cfg->theme.ok_hex, sizeof(cfg->theme.ok_hex), "#80deae");
    copy_str(cfg->theme.warn_hex, sizeof(cfg->theme.warn_hex), "#ffca79");
    cfg->theme.wallpaper_path[0] = '\0';
    cfg->theme.cell_shape = CELL_SHAPE_ROUNDED;
    cfg->theme.opacity = 0.82;
    cfg->theme.blur = 16;

    char term[128], term_id[64];
    pick_terminal(term, sizeof(term), term_id, sizeof(term_id));

    char cmd_buf[SPIRAL_STR_LONG];
    const char *browser = has_exe("chromium") ? "chromium --ozone-platform=wayland" :
                          has_exe("firefox") ? "firefox" : "xdg-open https://";
    const char *browser_id = has_exe("chromium") ? "chromium" : "firefox";

    /* 13 built-in widgets */
    snprintf(cmd_buf, sizeof(cmd_buf), "%s -e sh -c 'cal -3; echo; read -r _'", term);
    add_default_widget(cfg, "clock", "Clock", "CL", WIDGET_CLOCK, "#86efd0", cmd_buf, term_id);

    snprintf(cmd_buf, sizeof(cmd_buf), "%s -e sh -c 'command -v btop >/dev/null && exec btop || exec top'", term);
    add_default_widget(cfg, "system", "System", "SY", WIDGET_SYSTEM, "#8cb6ff", cmd_buf, term_id);

    terminal_script(cmd_buf, sizeof(cmd_buf), term,
                    "umask 077; mkdir -p \"$(dirname \"$1\")\"; touch \"$1\"; exec ${EDITOR:-nvim} \"$1\"",
                    cfg->notes_path);
    add_default_widget(cfg, "notes", "Notes", "NT", WIDGET_NOTES, "#ffca79", cmd_buf, "nvim");

    add_default_widget(cfg, "terminal", "Terminal", ">_", WIDGET_TERMINAL, "#89d2ff", term, term_id);

    snprintf(cmd_buf, sizeof(cmd_buf), "%s -e sh -c 'command -v playerctl >/dev/null && watch -n1 playerctl status || (echo No media player; read -r _)'", term);
    add_default_widget(cfg, "media", "Media", "MD", WIDGET_MEDIA, "#d3a4ff", cmd_buf, term_id);

    add_default_widget(cfg, "web", "Web", "WB", WIDGET_WEB, "#7cd9f5", browser, browser_id);

    snprintf(cmd_buf, sizeof(cmd_buf), "%s -e sh -c 'ip -br a; echo; command -v nmcli >/dev/null && nmcli device status; read -r _'", term);
    add_default_widget(cfg, "network", "Network", "NW", WIDGET_NETWORK, "#80deae", cmd_buf, term_id);

    snprintf(cmd_buf, sizeof(cmd_buf), "%s -e sh -c 'command -v yazi >/dev/null && exec yazi || (ls -la; read -r _)'", term);
    add_default_widget(cfg, "files", "Files", "FL", WIDGET_FILES, "#ffab81", cmd_buf, term_id);

    snprintf(cmd_buf, sizeof(cmd_buf), "%s -e sh -c 'echo Spiral App Launcher; ls /usr/share/applications | head -n 30; read -r _'", term);
    add_default_widget(cfg, "launcher", "Apps", "AP", WIDGET_LAUNCHER, "#f4a6cb", cmd_buf, term_id);

    terminal_script(cmd_buf, sizeof(cmd_buf), term,
                    "cat \"$1\" 2>/dev/null || echo Offline weather cache empty; read -r _",
                    cfg->weather_cache_path);
    add_default_widget(cfg, "weather", "Weather", "WX", WIDGET_WEATHER, "#7ee787", cmd_buf, term_id);

    add_default_widget(cfg, "ai", "Spiral AI", "AI", WIDGET_AI, "#bba4ff", term, term_id);

    add_default_widget(cfg, "settings", "Settings", "ST", WIDGET_SETTINGS, "#94b8ff", "", "spiral-settings");

    add_default_widget(cfg, "notifications", "Notifications", "NF", WIDGET_NOTIFICATIONS, "#ffd76e", "", "spiral-notifications");
}

bool spiral_config_add_custom_widget(struct spiral_config *cfg, char *out_id, size_t id_cap) {
    if (!cfg || cfg->widget_count >= SPIRAL_MAX_WIDGETS) return false;
    char id[SPIRAL_STR_SMALL];
    for (int num = 1; num < 1000; num++) {
        snprintf(id, sizeof(id), "custom_%d", num);
        bool exists = false;
        for (size_t i = 0; i < cfg->widget_count; i++) {
            if (strcmp(cfg->widgets[i].id, id) == 0) {
                exists = true;
                break;
            }
        }
        if (!exists) break;
    }
    struct spiral_widget_def *w = &cfg->widgets[cfg->widget_count++];
    memset(w, 0, sizeof(*w));
    copy_str(w->id, sizeof(w->id), id);
    copy_str(w->title, sizeof(w->title), "Custom");
    copy_str(w->icon, sizeof(w->icon), "WG");
    copy_str(w->accent_hex, sizeof(w->accent_hex), cfg->theme.accent_hex);
    w->kind = WIDGET_CUSTOM;
    w->enabled = true;
    if (out_id && id_cap > 0) copy_str(out_id, id_cap, id);
    return true;
}

bool spiral_config_add_auto_widget(struct spiral_config *cfg,
                                   const char *id,
                                   const char *title,
                                   const char *icon_name,
                                   const char *app_cmd,
                                   const char *app_id) {
    if (!cfg || !id || !id[0] || !title || !title[0] || !app_cmd || !app_cmd[0]) return false;
    if (cfg->widget_count >= SPIRAL_MAX_WIDGETS) return false;
    for (size_t i = 0; i < cfg->widget_count; i++) {
        if (strcmp(cfg->widgets[i].id, id) == 0) return false;
    }

    static const char *const palette[] = {
        "#86efd0", "#8cb6ff", "#ffca79", "#89d2ff", "#d3a4ff", "#7cd9f5",
        "#80deae", "#ffab81", "#f4a6cb", "#7ee787", "#bba4ff", "#94b8ff"
    };
    unsigned int hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)id; *p; p++) {
        hash ^= *p;
        hash *= 16777619u;
    }
    const char *accent = palette[hash % (sizeof(palette) / sizeof(palette[0]))];

    char short_icon[16];
    size_t ipos = 0;
    for (const char *p = title; *p && ipos < 2; p++) {
        if (isalnum((unsigned char)*p)) {
            short_icon[ipos++] = (char)toupper((unsigned char)*p);
        }
    }
    if (ipos == 0) {
        short_icon[0] = 'A';
        short_icon[1] = 'P';
        ipos = 2;
    }
    short_icon[ipos] = '\0';

    struct spiral_widget_def *w = &cfg->widgets[cfg->widget_count++];
    memset(w, 0, sizeof(*w));
    copy_str(w->id, sizeof(w->id), id);
    copy_str(w->title, sizeof(w->title), title);
    copy_str(w->icon, sizeof(w->icon), short_icon);
    copy_str(w->icon_name, sizeof(w->icon_name), icon_name);
    copy_str(w->app_cmd, sizeof(w->app_cmd), app_cmd);
    copy_str(w->app_id, sizeof(w->app_id), app_id);
    w->app_id[strcspn(w->app_id, "\r\n")] = '\0';
    copy_str(w->accent_hex, sizeof(w->accent_hex), accent);
    w->kind = WIDGET_CUSTOM;
    w->auto_added = true;
    w->enabled = true;
    return true;
}

bool spiral_config_remove_widget(struct spiral_config *cfg, size_t widget_idx) {
    if (!cfg || widget_idx >= cfg->widget_count) return false;
    if (spiral_config_is_builtin_widget_id(cfg->widgets[widget_idx].id)) return false;
    for (size_t i = widget_idx; i + 1 < cfg->widget_count; i++) {
        cfg->widgets[i] = cfg->widgets[i + 1];
    }
    cfg->widget_count--;
    memset(&cfg->widgets[cfg->widget_count], 0, sizeof(cfg->widgets[0]));
    return true;
}

static struct spiral_widget_def *find_or_create_widget(struct spiral_config *cfg, const char *id) {
    for (size_t i = 0; i < cfg->widget_count; i++) {
        if (strcmp(cfg->widgets[i].id, id) == 0) {
            return &cfg->widgets[i];
        }
    }
    if (cfg->widget_count >= SPIRAL_MAX_WIDGETS) return NULL;
    struct spiral_widget_def *w = &cfg->widgets[cfg->widget_count++];
    memset(w, 0, sizeof(*w));
    copy_str(w->id, sizeof(w->id), id);
    copy_str(w->title, sizeof(w->title), id);
    copy_str(w->icon, sizeof(w->icon), "WG");
    copy_str(w->accent_hex, sizeof(w->accent_hex), cfg->theme.accent_hex);
    w->kind = WIDGET_CUSTOM;
    w->enabled = true;
    return w;
}

bool spiral_config_load(struct spiral_config *cfg, const char *path_override) {
    if (path_override && path_override[0] != '\0') {
        copy_str(cfg->config_path, sizeof(cfg->config_path), path_override);
    }

    FILE *fp = fopen(cfg->config_path, "r");
    if (!fp) {
        return false;
    }

    char line[1024];
    char section[128] = "";

    while (fgets(line, sizeof(line), fp)) {
        char *p = trim(line);
        if (*p == '\0' || *p == '#' || *p == ';') continue;

        if (*p == '[') {
            char *end = strchr(p, ']');
            if (end) {
                *end = '\0';
                copy_str(section, sizeof(section), trim(p + 1));
            }
            continue;
        }

        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim(p);
        char *val = trim(eq + 1);

        /* Strip optional quotes */
        size_t vlen = strlen(val);
        if (vlen >= 2 && ((val[0] == '"' && val[vlen - 1] == '"') ||
                          (val[0] == '\'' && val[vlen - 1] == '\''))) {
            val[vlen - 1] = '\0';
            val++;
        }

        if (strcmp(section, "general") == 0 || section[0] == '\0') {
            if (strcmp(key, "max_cells") == 0) cfg->max_cells = spiral_normalize_max_cells(atoi(val));
            else if (strcmp(key, "cell_size") == 0) cfg->cell_size = spiral_normalize_cell_size(atoi(val));
            else if (strcmp(key, "cell_gap") == 0) cfg->cell_gap = spiral_normalize_cell_gap(atoi(val));
            else if (strcmp(key, "cell_shrink") == 0) cfg->cell_shrink = spiral_normalize_cell_shrink(atof(val));
            else if (strcmp(key, "show_numbers") == 0) cfg->show_numbers = parse_bool(val, false);
            else if (strcmp(key, "vim_keys") == 0) cfg->vim_keys = parse_bool(val, false);
            else if (strcmp(key, "save_notifications") == 0) cfg->save_notifications = parse_bool(val, true);
            else if (strcmp(key, "auto_add_apps") == 0) cfg->auto_add_apps = parse_bool(val, true);
            else if (strcmp(key, "auto_add_min_uses") == 0) {
                int mu = atoi(val);
                if (mu < 1) mu = 1;
                if (mu > 20) mu = 20;
                cfg->auto_add_min_uses = mu;
            }
            else if (strcmp(key, "scale") == 0) cfg->scale = spiral_normalize_scale(atof(val));
            else if (strcmp(key, "lock_after_min") == 0) cfg->lock_after_min = spiral_normalize_lock_after(atoi(val));
            else if (strcmp(key, "screen_off_min") == 0) cfg->screen_off_min = spiral_normalize_screen_off(atoi(val));
            else if (strcmp(key, "font_family") == 0) copy_str(cfg->font_family, sizeof(cfg->font_family), val);
            else if (strcmp(key, "weather_fetch") == 0) cfg->weather_fetch = parse_bool(val, false);
            else if (strcmp(key, "weather_location") == 0) copy_str(cfg->weather_location, sizeof(cfg->weather_location), val);
            else if (strcmp(key, "notes_path") == 0) copy_str(cfg->notes_path, sizeof(cfg->notes_path), val);
            else if (strcmp(key, "bookmarks_path") == 0) copy_str(cfg->bookmarks_path, sizeof(cfg->bookmarks_path), val);
            else if (strcmp(key, "state_path") == 0) copy_str(cfg->state_path, sizeof(cfg->state_path), val);
            else if (strcmp(key, "events_path") == 0) copy_str(cfg->events_path, sizeof(cfg->events_path), val);
            else if (strcmp(key, "weather_cache_path") == 0) copy_str(cfg->weather_cache_path, sizeof(cfg->weather_cache_path), val);
        } else if (strcmp(section, "input") == 0) {
            struct spiral_input_config *in = &cfg->input;
            if (strcmp(key, "kb_rules") == 0) copy_str(in->kb_rules, sizeof(in->kb_rules), val);
            else if (strcmp(key, "kb_model") == 0) copy_str(in->kb_model, sizeof(in->kb_model), val);
            else if (strcmp(key, "kb_layout") == 0) copy_str(in->kb_layout, sizeof(in->kb_layout), val);
            else if (strcmp(key, "kb_variant") == 0) copy_str(in->kb_variant, sizeof(in->kb_variant), val);
            else if (strcmp(key, "kb_options") == 0) copy_str(in->kb_options, sizeof(in->kb_options), val);
            else if (strcmp(key, "repeat_rate") == 0) in->repeat_rate = spiral_normalize_repeat_rate(atoi(val));
            else if (strcmp(key, "repeat_delay") == 0) in->repeat_delay = spiral_normalize_repeat_delay(atoi(val));
            else if (strcmp(key, "sensitivity") == 0) in->sensitivity = spiral_normalize_sensitivity(atof(val));
            else if (strcmp(key, "accel_profile") == 0) in->accel_profile = spiral_accel_profile_from_str(val);
            else if (strcmp(key, "natural_scroll") == 0) in->natural_scroll = parse_bool(val, false);
            else if (strcmp(key, "left_handed") == 0) in->left_handed = parse_bool(val, false);
            else if (strcmp(key, "scroll_factor") == 0) in->scroll_factor = spiral_normalize_scroll_factor(atof(val));
            else if (strcmp(key, "touchpad_natural_scroll") == 0) in->touchpad_natural_scroll = parse_bool(val, false);
            else if (strcmp(key, "tap_to_click") == 0) in->tap_to_click = parse_bool(val, true);
            else if (strcmp(key, "disable_while_typing") == 0) in->disable_while_typing = parse_bool(val, true);
            else if (strcmp(key, "touchpad_scroll_factor") == 0) in->touchpad_scroll_factor = spiral_normalize_scroll_factor(atof(val));
            else if (strcmp(key, "clickfinger_behavior") == 0) in->clickfinger_behavior = parse_bool(val, false);
        } else if (strcmp(section, "llm") == 0) {
            if (strcmp(key, "provider") == 0) {
                cfg->llm.provider = spiral_llm_provider_from_str(val);
            } else if (strcmp(key, "endpoint") == 0) copy_str(cfg->llm.endpoint, sizeof(cfg->llm.endpoint), val);
            else if (strcmp(key, "codex_model") == 0) copy_str(cfg->llm.codex_model, sizeof(cfg->llm.codex_model), val);
            else if (strcmp(key, "pi_model") == 0) copy_str(cfg->llm.pi_model, sizeof(cfg->llm.pi_model), val);
            else if (strcmp(key, "claude_model") == 0) copy_str(cfg->llm.claude_model, sizeof(cfg->llm.claude_model), val);
            else if (strcmp(key, "model") == 0) copy_str(cfg->llm.model, sizeof(cfg->llm.model), val);
            else if (strcmp(key, "api_key") == 0) copy_str(cfg->llm.api_key, sizeof(cfg->llm.api_key), val);
            else if (strcmp(key, "timeout_ms") == 0) cfg->llm.timeout_ms = atoi(val);
            else if (strcmp(key, "sync_interval_sec") == 0) cfg->llm.sync_interval_sec = atoi(val);
            else if (strcmp(key, "blend_weight") == 0) {
                double bw = atof(val);
                if (bw < 0.0) bw = 0.0;
                if (bw > 1.0) bw = 1.0;
                cfg->llm.blend_weight = bw;
            }
        } else if (strcmp(section, "theme") == 0) {
            if (strcmp(key, "bg") == 0) copy_str(cfg->theme.bg_hex, sizeof(cfg->theme.bg_hex), val);
            else if (strcmp(key, "surface") == 0) copy_str(cfg->theme.surface_hex, sizeof(cfg->theme.surface_hex), val);
            else if (strcmp(key, "surface_hover") == 0) copy_str(cfg->theme.surface_hover_hex, sizeof(cfg->theme.surface_hover_hex), val);
            else if (strcmp(key, "border") == 0) copy_str(cfg->theme.border_hex, sizeof(cfg->theme.border_hex), val);
            else if (strcmp(key, "accent") == 0) copy_str(cfg->theme.accent_hex, sizeof(cfg->theme.accent_hex), val);
            else if (strcmp(key, "text") == 0) copy_str(cfg->theme.text_hex, sizeof(cfg->theme.text_hex), val);
            else if (strcmp(key, "muted") == 0) copy_str(cfg->theme.muted_hex, sizeof(cfg->theme.muted_hex), val);
            else if (strcmp(key, "ok") == 0) copy_str(cfg->theme.ok_hex, sizeof(cfg->theme.ok_hex), val);
            else if (strcmp(key, "warn") == 0) copy_str(cfg->theme.warn_hex, sizeof(cfg->theme.warn_hex), val);
            else if (strcmp(key, "wallpaper") == 0) copy_str(cfg->theme.wallpaper_path, sizeof(cfg->theme.wallpaper_path), val);
            else if (strcmp(key, "cell_shape") == 0) cfg->theme.cell_shape = spiral_cell_shape_from_str(val);
            else if (strcmp(key, "opacity") == 0) {
                double op = atof(val);
                if (op < 0.20) op = 0.20;
                if (op > 1.00) op = 1.00;
                cfg->theme.opacity = op;
            } else if (strcmp(key, "blur") == 0) {
                int bl = atoi(val);
                if (bl < 0) bl = 0;
                if (bl > 40) bl = 40;
                cfg->theme.blur = bl;
            }
        } else if (strncmp(section, "widget.", 7) == 0) {
            const char *wid = section + 7;
            struct spiral_widget_def *w = find_or_create_widget(cfg, wid);
            if (!w) continue;
            if (strcmp(key, "title") == 0) copy_str(w->title, sizeof(w->title), val);
            else if (strcmp(key, "icon") == 0) copy_str(w->icon, sizeof(w->icon), val);
            else if (strcmp(key, "app_cmd") == 0) copy_str(w->app_cmd, sizeof(w->app_cmd), val);
            else if (strcmp(key, "app_id") == 0) copy_str(w->app_id, sizeof(w->app_id), val);
            else if (strcmp(key, "accent") == 0) copy_str(w->accent_hex, sizeof(w->accent_hex), val);
            else if (strcmp(key, "kind") == 0) w->kind = spiral_widget_kind_from_str(val);
            else if (strcmp(key, "custom_cmd") == 0) copy_str(w->custom_cmd, sizeof(w->custom_cmd), val);
            else if (strcmp(key, "icon_name") == 0) copy_str(w->icon_name, sizeof(w->icon_name), val);
            else if (strcmp(key, "auto_added") == 0) w->auto_added = parse_bool(val, false);
            else if (strcmp(key, "enabled") == 0) w->enabled = parse_bool(val, true);
        }
    }

    if (cfg->llm.api_key[0]) {
        struct stat st;
        if (fstat(fileno(fp), &st) == 0 && S_ISREG(st.st_mode) &&
            st.st_uid == geteuid() && (st.st_mode & 0077) &&
            fchmod(fileno(fp), st.st_mode & 0600) != 0)
            fprintf(stderr, "Spiral: cannot restrict API key file permissions\n");
    }
    fclose(fp);
    return true;
}

bool spiral_config_save(const struct spiral_config *cfg, const char *path_override) {
    if (!cfg) return false;
    const char *path = (path_override && path_override[0] != '\0') ? path_override : cfg->config_path;
    if (!path || path[0] == '\0') return false;

    char tmp_path[SPIRAL_STR_LONG + 16];
    FILE *fp = spiral_atomic_begin(path, tmp_path, sizeof(tmp_path));
    if (!fp) return false;

    fprintf(fp, "# Spiral configuration (managed by Spiral Settings)\n\n");

    fprintf(fp, "[general]\n");
    fprintf(fp, "max_cells = %d\n", spiral_normalize_max_cells(cfg->max_cells));
    fprintf(fp, "cell_size = %d\n", spiral_normalize_cell_size(cfg->cell_size));
    fprintf(fp, "cell_gap = %d\n", spiral_normalize_cell_gap(cfg->cell_gap));
    fprintf(fp, "cell_shrink = %.2f\n", spiral_normalize_cell_shrink(cfg->cell_shrink));
    fprintf(fp, "show_numbers = %s\n", cfg->show_numbers ? "true" : "false");
    fprintf(fp, "vim_keys = %s\n", cfg->vim_keys ? "true" : "false");
    fprintf(fp, "save_notifications = %s\n", cfg->save_notifications ? "true" : "false");
    fprintf(fp, "auto_add_apps = %s\n", cfg->auto_add_apps ? "true" : "false");
    fprintf(fp, "auto_add_min_uses = %d\n",
            cfg->auto_add_min_uses < 1 ? 1 : (cfg->auto_add_min_uses > 20 ? 20 : cfg->auto_add_min_uses));
    fprintf(fp, "font_family = %s\n", cfg->font_family);
    fprintf(fp, "scale = %.2f\n", spiral_normalize_scale(cfg->scale));
    fprintf(fp, "lock_after_min = %d\n", spiral_normalize_lock_after(cfg->lock_after_min));
    fprintf(fp, "screen_off_min = %d\n", spiral_normalize_screen_off(cfg->screen_off_min));
    fprintf(fp, "weather_fetch = %s\n", cfg->weather_fetch ? "true" : "false");
    fprintf(fp, "weather_location = %s\n", cfg->weather_location);
    fprintf(fp, "notes_path = %s\n", cfg->notes_path);
    fprintf(fp, "bookmarks_path = %s\n", cfg->bookmarks_path);
    fprintf(fp, "state_path = %s\n", cfg->state_path);
    fprintf(fp, "events_path = %s\n", cfg->events_path);
    fprintf(fp, "weather_cache_path = %s\n\n", cfg->weather_cache_path);

    fprintf(fp, "[input]\n");
    fprintf(fp, "kb_rules = %s\n", cfg->input.kb_rules);
    fprintf(fp, "kb_model = %s\n", cfg->input.kb_model);
    fprintf(fp, "kb_layout = %s\n", cfg->input.kb_layout);
    fprintf(fp, "kb_variant = %s\n", cfg->input.kb_variant);
    fprintf(fp, "kb_options = %s\n", cfg->input.kb_options);
    fprintf(fp, "repeat_rate = %d\n", spiral_normalize_repeat_rate(cfg->input.repeat_rate));
    fprintf(fp, "repeat_delay = %d\n", spiral_normalize_repeat_delay(cfg->input.repeat_delay));
    fprintf(fp, "sensitivity = %.2f\n", spiral_normalize_sensitivity(cfg->input.sensitivity));
    fprintf(fp, "accel_profile = %s\n", spiral_accel_profile_to_str(cfg->input.accel_profile));
    fprintf(fp, "natural_scroll = %s\n", cfg->input.natural_scroll ? "true" : "false");
    fprintf(fp, "left_handed = %s\n", cfg->input.left_handed ? "true" : "false");
    fprintf(fp, "scroll_factor = %.2f\n", spiral_normalize_scroll_factor(cfg->input.scroll_factor));
    fprintf(fp, "touchpad_natural_scroll = %s\n", cfg->input.touchpad_natural_scroll ? "true" : "false");
    fprintf(fp, "tap_to_click = %s\n", cfg->input.tap_to_click ? "true" : "false");
    fprintf(fp, "disable_while_typing = %s\n", cfg->input.disable_while_typing ? "true" : "false");
    fprintf(fp, "touchpad_scroll_factor = %.2f\n", spiral_normalize_scroll_factor(cfg->input.touchpad_scroll_factor));
    fprintf(fp, "clickfinger_behavior = %s\n\n", cfg->input.clickfinger_behavior ? "true" : "false");

    fprintf(fp, "[llm]\n");
    fprintf(fp, "provider = %s\n", spiral_llm_provider_to_str(cfg->llm.provider));
    fprintf(fp, "endpoint = %s\n", cfg->llm.endpoint);
    fprintf(fp, "model = %s\n", cfg->llm.model);
    if (cfg->llm.codex_model[0]) fprintf(fp, "codex_model = %s\n", cfg->llm.codex_model);
    if (cfg->llm.pi_model[0]) fprintf(fp, "pi_model = %s\n", cfg->llm.pi_model);
    if (cfg->llm.claude_model[0]) fprintf(fp, "claude_model = %s\n", cfg->llm.claude_model);
    fprintf(fp, "api_key = %s\n", cfg->llm.api_key);
    fprintf(fp, "timeout_ms = %d\n", cfg->llm.timeout_ms);
    fprintf(fp, "sync_interval_sec = %d\n", cfg->llm.sync_interval_sec);
    fprintf(fp, "blend_weight = %.2f\n\n", cfg->llm.blend_weight);

    fprintf(fp, "[theme]\n");
    fprintf(fp, "bg = %s\n", cfg->theme.bg_hex);
    fprintf(fp, "surface = %s\n", cfg->theme.surface_hex);
    fprintf(fp, "surface_hover = %s\n", cfg->theme.surface_hover_hex);
    fprintf(fp, "border = %s\n", cfg->theme.border_hex);
    fprintf(fp, "accent = %s\n", cfg->theme.accent_hex);
    fprintf(fp, "text = %s\n", cfg->theme.text_hex);
    fprintf(fp, "muted = %s\n", cfg->theme.muted_hex);
    fprintf(fp, "ok = %s\n", cfg->theme.ok_hex);
    fprintf(fp, "warn = %s\n", cfg->theme.warn_hex);
    fprintf(fp, "wallpaper = %s\n", cfg->theme.wallpaper_path);
    fprintf(fp, "cell_shape = %s\n", spiral_cell_shape_to_str(cfg->theme.cell_shape));
    fprintf(fp, "opacity = %.2f\n", cfg->theme.opacity);
    fprintf(fp, "blur = %d\n", cfg->theme.blur);

    for (size_t i = 0; i < cfg->widget_count; i++) {
        const struct spiral_widget_def *w = &cfg->widgets[i];
        fprintf(fp, "\n[widget.%s]\n", w->id);
        fprintf(fp, "title = %s\n", w->title);
        fprintf(fp, "icon = %s\n", w->icon);
        fprintf(fp, "kind = %s\n", spiral_widget_kind_to_str(w->kind));
        fprintf(fp, "app_cmd = %s\n", w->app_cmd);
        fprintf(fp, "app_id = %s\n", w->app_id);
        fprintf(fp, "accent = %s\n", w->accent_hex);
        if (w->custom_cmd[0]) {
            fprintf(fp, "custom_cmd = %s\n", w->custom_cmd);
        }
        if (w->icon_name[0]) {
            fprintf(fp, "icon_name = %s\n", w->icon_name);
        }
        if (w->auto_added) {
            fprintf(fp, "auto_added = true\n");
        }
        fprintf(fp, "enabled = %s\n", w->enabled ? "true" : "false");
    }

    return spiral_atomic_commit(fp, tmp_path, path);
}
