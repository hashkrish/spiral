#include "spiral_apps.h"
#include "spiral_osd.h"
#include "spiral_weather.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

enum app_action_id {
    AACT_HOME = 1,
    AACT_REFRESH,
    AACT_SW_TOGGLE,
    AACT_SW_RESET,
    AACT_EXTERNAL,
    AACT_ADD_NOTE,
    AACT_MEDIA_PLAY,
    AACT_MEDIA_NEXT,
    AACT_MEDIA_PREV,
    AACT_MEDIA_VOL_UP,
    AACT_MEDIA_VOL_DOWN,
    AACT_MEDIA_MUTE,
    AACT_FILES_UP,
    AACT_FILES_HIDDEN,
    AACT_FILES_CLEAR_WALL,
    AACT_WEATHER_LOC,
    AACT_WEATHER_FETCH,
    AACT_WEATHER_NOTE,
    AACT_WEB_BROWSER,
    AACT_WEB_ADD,
    AACT_LOCK,
    AACT_NOTIFY_DND,
    AACT_NOTIFY_CLEAR,
    AACT_NOTIFY_DISMISS,
    AACT_NOTIFY_BACK,
    AACT_SUSPEND,
    AACT_RESTART,
    AACT_POWEROFF
};

#define CONFIRM_SEC 5

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static void trim_ws(char *s) {
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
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

static bool matches_query(const char *a, const char *b, const char *query) {
    if (!query || !query[0]) return true;
    const char *p = query;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        size_t len = (size_t)(p - start);
        if (!contains_ci_range(a, start, len) && !contains_ci_range(b, start, len)) {
            return false;
        }
    }
    return true;
}

/* Split in place. Quotes group arguments, shell expansions are never evaluated. */
bool spiral_parse_argv(char *command, char **argv, size_t capacity) {
    char *src = command, *dst = command;
    size_t count = 0;
    while (*src) {
        while (isspace((unsigned char)*src)) src++;
        if (!*src) break;
        if (count + 1 >= capacity) return false;
        argv[count++] = dst;
        char quote = 0;
        while (*src) {
            char c = *src++;
            if (!quote && isspace((unsigned char)c)) break;
            if (quote && c == quote) {
                quote = 0;
            } else if (!quote && (c == '\'' || c == '"')) {
                quote = c;
            } else if (c == '\\' && quote != '\'') {
                if (!*src) return false;
                *dst++ = *src++;
            } else {
                *dst++ = c;
            }
        }
        if (quote) return false;
        *dst++ = '\0';
    }
    if (!count || !argv[0][0]) return false;
    argv[count] = NULL;
    return true;
}

void spiral_shell_quote(const char *in, char *out, size_t cap) {
    if (!out || cap < 3) return;
    size_t pos = 0;
    out[pos++] = '\'';
    if (in) {
        for (const char *p = in; *p && pos + 5 < cap; p++) {
            if (*p == '\'') {
                memcpy(out + pos, "'\\''", 4);
                pos += 4;
            } else {
                out[pos++] = *p;
            }
        }
    }
    out[pos++] = '\'';
    out[pos] = '\0';
}

static const char *find_widget_cmd(const struct spiral_config *cfg, enum spiral_widget_kind kind) {
    for (size_t i = 0; i < cfg->widget_count; i++) {
        if (cfg->widgets[i].kind == kind && cfg->widgets[i].app_cmd[0]) {
            return cfg->widgets[i].app_cmd;
        }
    }
    return "";
}

static const char *basename_ptr(const char *path) {
    if (!path || !path[0]) return "/";
    if (strcmp(path, "/") == 0) return "/";
    const char *s = strrchr(path, '/');
    return (s && s[1]) ? s + 1 : path;
}

static void parent_dir(const char *path, char *out, size_t cap) {
    if (!path || !path[0] || strcmp(path, "/") == 0) {
        safe_copy(out, cap, "/");
        return;
    }
    safe_copy(out, cap, path);
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/') out[--len] = '\0';
    char *slash = strrchr(out, '/');
    if (!slash || slash == out) safe_copy(out, cap, "/");
    else *slash = '\0';
}

enum spiral_app_kind spiral_app_kind_for_widget(enum spiral_widget_kind kind) {
    switch (kind) {
    case WIDGET_CLOCK:    return SPIRAL_APP_CLOCK;
    case WIDGET_SYSTEM:   return SPIRAL_APP_SYSTEM;
    case WIDGET_NOTES:    return SPIRAL_APP_NOTES;
    case WIDGET_MEDIA:    return SPIRAL_APP_MEDIA;
    case WIDGET_NETWORK:  return SPIRAL_APP_NETWORK;
    case WIDGET_FILES:    return SPIRAL_APP_FILES;
    case WIDGET_LAUNCHER: return SPIRAL_APP_LAUNCHER;
    case WIDGET_WEATHER:  return SPIRAL_APP_WEATHER;
    case WIDGET_NOTIFICATIONS: return SPIRAL_APP_NOTIFICATIONS;
    case WIDGET_WEB:      return SPIRAL_APP_WEB;
    default:              return SPIRAL_APP_NONE;
    }
}

enum spiral_app_kind spiral_app_kind_from_name(const char *name) {
    if (!name || !name[0]) return SPIRAL_APP_NONE;
    if (strcasecmp(name, "clock") == 0) return SPIRAL_APP_CLOCK;
    if (strcasecmp(name, "system") == 0) return SPIRAL_APP_SYSTEM;
    if (strcasecmp(name, "notes") == 0) return SPIRAL_APP_NOTES;
    if (strcasecmp(name, "media") == 0) return SPIRAL_APP_MEDIA;
    if (strcasecmp(name, "network") == 0) return SPIRAL_APP_NETWORK;
    if (strcasecmp(name, "files") == 0) return SPIRAL_APP_FILES;
    if (strcasecmp(name, "apps") == 0 || strcasecmp(name, "launcher") == 0) return SPIRAL_APP_LAUNCHER;
    if (strcasecmp(name, "weather") == 0) return SPIRAL_APP_WEATHER;
    if (strcasecmp(name, "notifications") == 0) return SPIRAL_APP_NOTIFICATIONS;
    if (strcasecmp(name, "web") == 0 || strcasecmp(name, "bookmarks") == 0) return SPIRAL_APP_WEB;
    return SPIRAL_APP_NONE;
}

const char *spiral_app_kind_name(enum spiral_app_kind kind) {
    switch (kind) {
    case SPIRAL_APP_CLOCK:    return "Clock";
    case SPIRAL_APP_SYSTEM:   return "System";
    case SPIRAL_APP_NOTES:    return "Notes";
    case SPIRAL_APP_MEDIA:    return "Media";
    case SPIRAL_APP_NETWORK:  return "Network";
    case SPIRAL_APP_FILES:    return "Files";
    case SPIRAL_APP_LAUNCHER: return "Apps";
    case SPIRAL_APP_WEATHER:  return "Weather";
    case SPIRAL_APP_WEB:      return "Web";
    case SPIRAL_APP_NOTIFICATIONS: return "Notifications";
    default:                  return "Home";
    }
}

static bool load_lines(const char *path, char lines[SPIRAL_APP_MAX_LINES][SPIRAL_STR_MED], size_t *out_count) {
    *out_count = 0;
    if (!path || !path[0]) return false;
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char buf[SPIRAL_STR_MED];
    while (fgets(buf, sizeof(buf), fp) && *out_count < SPIRAL_APP_MAX_LINES) {
        trim_ws(buf);
        if (!buf[0] || buf[0] == '#') continue;
        safe_copy(lines[(*out_count)++], SPIRAL_STR_MED, buf);
    }
    fclose(fp);
    return true;
}

static bool save_lines(const char *path, const char (*lines)[SPIRAL_STR_MED], size_t count) {
    if (!path || !path[0]) return false;
    char tmp[SPIRAL_STR_LONG + 16];
    FILE *fp = spiral_atomic_begin(path, tmp, sizeof(tmp));
    if (!fp) return false;
    for (size_t i = 0; i < count; i++) {
        fprintf(fp, "%s\n", lines[i]);
    }
    return spiral_atomic_commit(fp, tmp, path);
}

static void read_sys_extras(struct spiral_app_state *app) {
    safe_copy(app->sys_host, sizeof(app->sys_host), "linux");
    gethostname(app->sys_host, sizeof(app->sys_host));

    safe_copy(app->sys_uptime, sizeof(app->sys_uptime), "--");
    FILE *fp = fopen("/proc/uptime", "r");
    if (fp) {
        double secs = 0.0;
        if (fscanf(fp, "%lf", &secs) == 1) {
            long total_m = (long)(secs / 60.0);
            long d = total_m / (60 * 24);
            long h = (total_m / 60) % 24;
            long m = total_m % 60;
            if (d > 0) snprintf(app->sys_uptime, sizeof(app->sys_uptime), "%ldd %ldh", d, h);
            else snprintf(app->sys_uptime, sizeof(app->sys_uptime), "%ldh %ldm", h, m);
        }
        fclose(fp);
    }

    safe_copy(app->sys_kernel, sizeof(app->sys_kernel), "linux");
    struct utsname uts;
    if (uname(&uts) == 0) {
        char rel[SPIRAL_STR_SMALL];
        safe_copy(rel, sizeof(rel), uts.release);
        char *dash = strchr(rel, '-');
        if (dash) *dash = '\0';
        safe_copy(app->sys_kernel, sizeof(app->sys_kernel), rel);
    }

    app->disk_pct = 0.0;
    app->disk_free_gb = 0.0;
    struct statvfs vfs;
    if (statvfs("/", &vfs) == 0 && vfs.f_blocks > 0) {
        double total = (double)vfs.f_blocks * (double)vfs.f_frsize;
        double avail = (double)vfs.f_bavail * (double)vfs.f_frsize;
        app->disk_free_gb = avail / (1024.0 * 1024.0 * 1024.0);
        app->disk_pct = 100.0 * (total - avail) / total;
    }

    safe_copy(app->net_dns, sizeof(app->net_dns), "None");
    fp = fopen("/etc/resolv.conf", "r");
    if (fp) {
        char line[160];
        while (fgets(line, sizeof(line), fp)) {
            char ns[64];
            if (sscanf(line, "nameserver %63s", ns) == 1) {
                safe_copy(app->net_dns, sizeof(app->net_dns), ns);
                break;
            }
        }
        fclose(fp);
    }
}

static int cmp_file_entry(const void *a, const void *b) {
    const struct spiral_file_entry *fa = a;
    const struct spiral_file_entry *fb = b;
    if (fa->is_dir != fb->is_dir) return fa->is_dir ? -1 : 1;
    return strcasecmp(fa->name, fb->name);
}

static bool file_path(const struct spiral_app_state *app, const char *name, char *path, size_t cap) {
    int n = snprintf(path, cap, "%s/%s", !strcmp(app->files_cwd, "/") ? "" : app->files_cwd, name);
    return n >= 0 && (size_t)n < cap && !strpbrk(path, "\r\n");
}

static void scan_files(struct spiral_app_state *app) {
    app->file_count = 0;
    DIR *d = opendir(app->files_cwd);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && app->file_count < SPIRAL_APP_MAX_FILES) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (!app->files_show_hidden && ent->d_name[0] == '.') continue;
        char full[SPIRAL_STR_LONG];
        if (strlen(ent->d_name) >= sizeof(app->files[0].name) ||
            !file_path(app, ent->d_name, full, sizeof(full))) continue;
        struct stat st;
        bool is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        struct spiral_file_entry *fe = &app->files[app->file_count++];
        safe_copy(fe->name, sizeof(fe->name), ent->d_name);
        fe->is_dir = is_dir;
    }
    closedir(d);
    if (app->file_count > 1) {
        qsort(app->files, app->file_count, sizeof(app->files[0]), cmp_file_entry);
    }
}

static void strip_exec_codes(const char *src, char *dst, size_t cap) {
    size_t pos = 0;
    for (const char *p = src; *p && pos + 1 < cap; p++) {
        if (*p == '%' && p[1]) {
            if (p[1] == '%') dst[pos++] = '%';
            p++;
            continue;
        }
        dst[pos++] = *p;
    }
    while (pos > 0 && isspace((unsigned char)dst[pos - 1])) pos--;
    dst[pos] = '\0';
}

static int cmp_desktop(const void *a, const void *b) {
    const struct spiral_desktop_entry *da = a;
    const struct spiral_desktop_entry *db = b;
    return strcasecmp(da->name, db->name);
}

static void scan_desktop_dir_into(struct spiral_desktop_entry *entries,
                                  size_t *count, size_t max_entries,
                                  const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *count < max_entries) {
        const char *dot = strrchr(ent->d_name, '.');
        if (!dot || strcmp(dot, ".desktop") != 0) continue;
        char full[SPIRAL_STR_LONG];
        snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        FILE *fp = fopen(full, "r");
        if (!fp) continue;

        bool in_entry = false, hidden = false;
        char name[SPIRAL_STR_SMALL] = "";
        char icon[SPIRAL_STR_SMALL] = "";
        char wm_class[SPIRAL_STR_SMALL] = "";
        char exec_raw[SPIRAL_STR_LONG] = "";
        char line[SPIRAL_STR_LONG];
        while (fgets(line, sizeof(line), fp)) {
            trim_ws(line);
            if (line[0] == '[') {
                in_entry = (strcmp(line, "[Desktop Entry]") == 0);
                continue;
            }
            if (!in_entry) continue;
            if (strncmp(line, "Name=", 5) == 0 && !name[0]) {
                safe_copy(name, sizeof(name), line + 5);
            } else if (strncmp(line, "Icon=", 5) == 0 && !icon[0]) {
                safe_copy(icon, sizeof(icon), line + 5);
            } else if (strncmp(line, "StartupWMClass=", 15) == 0 && !wm_class[0]) {
                safe_copy(wm_class, sizeof(wm_class), line + 15);
            } else if (strncmp(line, "Exec=", 5) == 0 && !exec_raw[0]) {
                safe_copy(exec_raw, sizeof(exec_raw), line + 5);
            } else if (strcmp(line, "NoDisplay=true") == 0 || strcmp(line, "Hidden=true") == 0) {
                hidden = true;
            }
        }
        fclose(fp);
        if (hidden || !name[0] || !exec_raw[0]) continue;

        bool dup = false;
        for (size_t i = 0; i < *count; i++) {
            if (strcasecmp(entries[i].name, name) == 0) { dup = true; break; }
        }
        if (dup) continue;

        struct spiral_desktop_entry *de = &entries[(*count)++];
        memset(de, 0, sizeof(*de));
        size_t stem_len = (size_t)(dot - ent->d_name);
        if (stem_len >= sizeof(de->desktop_id)) stem_len = sizeof(de->desktop_id) - 1;
        memcpy(de->desktop_id, ent->d_name, stem_len);
        de->desktop_id[stem_len] = '\0';
        safe_copy(de->wm_class, sizeof(de->wm_class), wm_class);
        safe_copy(de->name, sizeof(de->name), name);
        safe_copy(de->icon, sizeof(de->icon), icon);
        strip_exec_codes(exec_raw, de->exec, sizeof(de->exec));
    }
    closedir(d);
}

size_t spiral_desktop_scan(struct spiral_desktop_entry *out, size_t max_entries) {
    if (!out || max_entries == 0) return 0;
    size_t count = 0;
    const char *home = getenv("HOME");
    if (home && home[0]) {
        char local_dir[SPIRAL_STR_LONG];
        snprintf(local_dir, sizeof(local_dir), "%s/.local/share/applications", home);
        scan_desktop_dir_into(out, &count, max_entries, local_dir);
    }
    scan_desktop_dir_into(out, &count, max_entries, "/usr/share/applications");
    if (count > 1) {
        qsort(out, count, sizeof(out[0]), cmp_desktop);
    }
    return count;
}

static void scan_desktop_apps(struct spiral_app_state *app) {
    app->app_count = spiral_desktop_scan(app->apps, SPIRAL_APP_MAX_DESKTOP);
}

static bool str_eq_ci_nonempty(const char *a, const char *b) {
    return a && b && a[0] && b[0] && strcasecmp(a, b) == 0;
}

static const char *rdns_tail(const char *id) {
    if (!id) return "";
    const char *dot = strrchr(id, '.');
    return (dot && dot[1]) ? dot + 1 : id;
}

static void exec_basename_tok(const char *exec_cmd, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!exec_cmd) return;
    const char *p = exec_cmd;
    while (*p && isspace((unsigned char)*p)) p++;
    if (strncmp(p, "env ", 4) == 0) {
        p += 4;
        while (*p) {
            while (*p && isspace((unsigned char)*p)) p++;
            const char *eq = strchr(p, '=');
            const char *sp = strchr(p, ' ');
            if (eq && (!sp || eq < sp)) {
                p = sp ? sp + 1 : "";
            } else {
                break;
            }
        }
    }
    char tok[SPIRAL_STR_SMALL];
    size_t n = 0;
    bool quote = (*p == '"' || *p == '\'');
    char qch = quote ? *p++ : '\0';
    while (*p && n + 1 < sizeof(tok)) {
        if (quote ? (*p == qch) : isspace((unsigned char)*p)) break;
        tok[n++] = *p++;
    }
    tok[n] = '\0';
    const char *slash = strrchr(tok, '/');
    safe_copy(out, cap, (slash && slash[1]) ? slash + 1 : tok);
}

const struct spiral_desktop_entry *spiral_desktop_find_for_usage(
    const struct spiral_desktop_entry *entries, size_t count,
    const char *app_id, const char *exec_cmd, const char *title) {
    if (!entries || count == 0) return NULL;

    /* 1. Exact Exec= match */
    if (exec_cmd && exec_cmd[0]) {
        for (size_t i = 0; i < count; i++) {
            if (str_eq_ci_nonempty(entries[i].exec, exec_cmd)) return &entries[i];
        }
    }

    /* 2. Exact StartupWMClass= match */
    if (app_id && app_id[0]) {
        for (size_t i = 0; i < count; i++) {
            if (str_eq_ci_nonempty(entries[i].wm_class, app_id)) return &entries[i];
        }
        /* 3. Exact desktop_id or reverse-DNS basename match */
        const char *id_tail = rdns_tail(app_id);
        for (size_t i = 0; i < count; i++) {
            if (str_eq_ci_nonempty(entries[i].desktop_id, app_id) ||
                str_eq_ci_nonempty(rdns_tail(entries[i].desktop_id), id_tail)) {
                return &entries[i];
            }
        }
        /* 4. Exact Name= match against app_id */
        for (size_t i = 0; i < count; i++) {
            if (str_eq_ci_nonempty(entries[i].name, app_id)) return &entries[i];
        }
    }

    /* 5. Exact Name= match against title */
    if (title && title[0]) {
        for (size_t i = 0; i < count; i++) {
            if (str_eq_ci_nonempty(entries[i].name, title)) return &entries[i];
        }
    }

    /* 6. Fuzzy match on exec basename or sufficiently long app_id token */
    if (app_id && strlen(app_id) >= 4) {
        char id_low[SPIRAL_STR_SMALL];
        safe_copy(id_low, sizeof(id_low), rdns_tail(app_id));
        if (strlen(id_low) >= 4) {
            for (size_t i = 0; i < count; i++) {
                char bin[SPIRAL_STR_SMALL];
                exec_basename_tok(entries[i].exec, bin, sizeof(bin));
                if (str_eq_ci_nonempty(bin, id_low) ||
                    contains_ci_range(entries[i].desktop_id, id_low, strlen(id_low)) ||
                    (entries[i].wm_class[0] &&
                     contains_ci_range(entries[i].wm_class, id_low, strlen(id_low)))) {
                    return &entries[i];
                }
            }
        }
    }

    if (exec_cmd && exec_cmd[0]) {
        char target_bin[SPIRAL_STR_SMALL];
        exec_basename_tok(exec_cmd, target_bin, sizeof(target_bin));
        if (strlen(target_bin) >= 4) {
            for (size_t i = 0; i < count; i++) {
                char bin[SPIRAL_STR_SMALL];
                exec_basename_tok(entries[i].exec, bin, sizeof(bin));
                if (str_eq_ci_nonempty(bin, target_bin)) return &entries[i];
            }
        }
    }

    return NULL;
}

static bool is_image_filename(const char *name);

static void push_cell(struct spiral_app_state *app, enum spiral_app_cell_kind kind, int value,
                      enum spiral_ds_icon icon, const char *title, const char *subline,
                      const char *accent) {
    if (app->cell_count >= SPIRAL_MAX_CELLS) return;
    struct spiral_app_cell *c = &app->cells[app->cell_count++];
    memset(c, 0, sizeof(*c));
    c->kind = kind;
    c->value = value;
    c->spec.icon = icon;
    c->spec.meter = -1.0;
    safe_copy(c->spec.title, sizeof(c->spec.title), title);
    safe_copy(c->spec.subline, sizeof(c->spec.subline), subline);
    safe_copy(c->spec.accent_hex, sizeof(c->spec.accent_hex), accent);
}

static bool note_is_done(const char *line) {
    return strncmp(line, "[x] ", 4) == 0 || strncmp(line, "[X] ", 4) == 0;
}

static const char *note_display_text(const char *line) {
    if (note_is_done(line) || strncmp(line, "[ ] ", 4) == 0) return line + 4;
    return line;
}

static void notification_when(time_t when, char *out, size_t cap) {
    struct tm tm_n, tm_now;
    time_t now = time(NULL);
    localtime_r(&when, &tm_n);
    localtime_r(&now, &tm_now);
    bool today = tm_n.tm_yday == tm_now.tm_yday && tm_n.tm_year == tm_now.tm_year;
    strftime(out, cap, today ? "%H:%M" : "%d %b %H:%M", &tm_n);
}

/* The message sits in the center; each thing you can do with it is a tile. */
static void build_notification_detail(struct spiral_app_state *app,
                                      const struct spiral_notification *n) {
    struct spiral_tile_spec *hub = &app->cells[0].spec;
    char when[32];
    notification_when(n->when, when, sizeof(when));
    hub->icon = DS_ICON_BELL;
    spiral_notify_copy(hub->title, sizeof(hub->title), n->summary);
    snprintf(hub->subline, sizeof(hub->subline), "%s · %s", n->app[0] ? n->app : "App", when);
    spiral_notify_copy(hub->preview_text, sizeof(hub->preview_text),
                       n->body[0] ? n->body : n->summary);
    if (n->has_default_action)
        push_cell(app, ACELL_NOTIFY_ACTION, -1, DS_ICON_PLAY, "Open", "Default action", "#7ee787");
    for (int i = 0; i < n->action_count; i++)
        push_cell(app, ACELL_NOTIFY_ACTION, i, DS_ICON_NEXT, n->actions[i].label, "Action", "#7cd9f5");
    push_cell(app, ACELL_ACTION, AACT_NOTIFY_DISMISS, DS_ICON_CLOSE, "Dismiss", "Remove", "#ffab81");
    push_cell(app, ACELL_ACTION, AACT_NOTIFY_BACK, DS_ICON_BACK, "Back", "Inbox", "#89d2ff");
}

static void build_cells(struct spiral_app_state *app,
                        const struct spiral_config *cfg,
                        const struct spiral_widget_store *store) {
    app->cell_count = 1; /* Reserve rank 0 for the center hub */
    app->match_count = 0;
    memset(&app->cells[0], 0, sizeof(app->cells[0]));
    app->cells[0].kind = ACELL_HUB;
    app->cells[0].spec.meter = -1.0;
    bool filtering = (app->search_query[0] != '\0');

    time_t now = time(NULL);
    struct tm tm_loc, tm_utc;
    localtime_r(&now, &tm_loc);
    gmtime_r(&now, &tm_utc);

    switch (app->kind) {
    case SPIRAL_APP_CLOCK: {
        char hm[32], sec[32], date[64], utc[32], utc_d[64], tz[64], daywk[64], sw[32];
        strftime(hm, sizeof(hm), "%H:%M", &tm_loc);
        strftime(sec, sizeof(sec), ":%S", &tm_loc);
        strftime(date, sizeof(date), "%a, %d %b %Y", &tm_loc);
        strftime(utc, sizeof(utc), "%H:%M", &tm_utc);
        strftime(utc_d, sizeof(utc_d), "%d %b UTC", &tm_utc);
        strftime(tz, sizeof(tz), "%Z %z", &tm_loc);
        int wk = 1 + (tm_loc.tm_yday / 7);
        snprintf(daywk, sizeof(daywk), "Day %d · Wk %d", tm_loc.tm_yday + 1, wk);
        double elapsed = app->sw_elapsed + (app->sw_running ? difftime(now, app->sw_start) : 0.0);
        int es = (int)(elapsed < 0 ? 0 : elapsed);
        snprintf(sw, sizeof(sw), "%02d:%02d", es / 60, es % 60);

        app->cells[0].spec.icon = DS_ICON_CLOCK;
        app->cells[0].spec.title_scale = 0.20;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title), hm);
        safe_copy(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline), date);

        push_cell(app, ACELL_INFO, 0, DS_ICON_CLOCK, sec, daywk, "#86efd0");
        push_cell(app, ACELL_ACTION, AACT_SW_TOGGLE, app->sw_running ? DS_ICON_PAUSE : DS_ICON_PLAY,
                  app->sw_running ? "Pause" : "Stopwatch", sw, "#7cd9f5");
        app->cells[app->cell_count - 1].spec.has_dot = app->sw_running;
        app->cells[app->cell_count - 1].spec.dot_ok = true;
        push_cell(app, ACELL_ACTION, AACT_SW_RESET, DS_ICON_REFRESH, "Reset", "00:00", "#ffca79");
        push_cell(app, ACELL_INFO, 0, DS_ICON_WEB, utc, utc_d, "#8cb6ff");
        push_cell(app, ACELL_INFO, 0, DS_ICON_CLOCK, tz, "Local time", "#bba4ff");
        push_cell(app, ACELL_ACTION, AACT_EXTERNAL, DS_ICON_NOTES, "Calendar", "Open cal -3", "#ffab81");
        push_cell(app, ACELL_ACTION, AACT_REFRESH, DS_ICON_REFRESH, "Refresh", "Sync time", "#80deae");
        push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        break;
    }
    case SPIRAL_APP_SYSTEM: {
        const struct spiral_sys_metrics *sys = store ? &store->sys : NULL;
        double cpu = sys ? sys->cpu_pct : 0.0;
        double mem = sys ? sys->mem_pct : 0.0;
        double load1 = sys ? sys->load1 : 0.0;
        int bat = sys ? sys->battery_pct : -1;
        bool chg = sys ? sys->battery_charging : false;
        char buf[64], sub[96];

        app->cells[0].spec.icon = DS_ICON_SYSTEM;
        snprintf(app->cells[0].spec.title, sizeof(app->cells[0].spec.title), "CPU %.0f%%", cpu);
        snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline), "Load %.2f · %s", load1, app->sys_host);
        app->cells[0].spec.meter = cpu / 100.0;

        snprintf(buf, sizeof(buf), "RAM %.0f%%", mem);
        snprintf(sub, sizeof(sub), "%d / %d MB", sys ? sys->mem_used_mb : 0, sys ? sys->mem_total_mb : 0);
        push_cell(app, ACELL_INFO, 0, DS_ICON_SYSTEM, buf, sub, "#8cb6ff");
        app->cells[app->cell_count - 1].spec.meter = mem / 100.0;

        if (bat >= 0) {
            snprintf(buf, sizeof(buf), "Bat %d%%", bat);
            snprintf(sub, sizeof(sub), "%s", chg ? "Charging" : "Discharging");
            push_cell(app, ACELL_INFO, 0, DS_ICON_SYSTEM, buf, sub, bat <= 20 && !chg ? cfg->theme.warn_hex : "#80deae");
            app->cells[app->cell_count - 1].spec.meter = bat / 100.0;
            app->cells[app->cell_count - 1].spec.is_alert = (bat <= 20 && !chg);
        } else {
            push_cell(app, ACELL_INFO, 0, DS_ICON_SYSTEM, "Power", "AC connected", "#80deae");
        }

        snprintf(buf, sizeof(buf), "Disk %.0f%%", app->disk_pct);
        snprintf(sub, sizeof(sub), "%.1f GB free", app->disk_free_gb);
        push_cell(app, ACELL_INFO, 0, DS_ICON_FILES, buf, sub, "#ffab81");
        app->cells[app->cell_count - 1].spec.meter = app->disk_pct / 100.0;

        push_cell(app, ACELL_INFO, 0, DS_ICON_CLOCK, app->sys_uptime, "Uptime", "#86efd0");
        push_cell(app, ACELL_INFO, 0, DS_ICON_SETTINGS, app->sys_kernel, "Kernel", "#bba4ff");
        push_cell(app, ACELL_ACTION, AACT_EXTERNAL, DS_ICON_TERMINAL, "Monitor", "Open btop", "#89d2ff");
        push_cell(app, ACELL_ACTION, AACT_LOCK, DS_ICON_LOCK, "Lock", "Super+L", "#ffca79");
        push_cell(app, ACELL_ACTION, AACT_SUSPEND, DS_ICON_SUSPEND, "Suspend", "Sleep", "#bba4ff");
        for (int a = AACT_RESTART; a <= AACT_POWEROFF; a++) {
            bool restart = a == AACT_RESTART;
            bool armed = app->confirm_action == a && now <= app->confirm_until;
            push_cell(app, ACELL_ACTION, a, restart ? DS_ICON_REFRESH : DS_ICON_POWER,
                      armed ? "Press again" : restart ? "Restart" : "Shut down",
                      armed ? (restart ? "to restart" : "to shut down")
                            : (restart ? "Reboot" : "Power off"),
                      restart ? "#ffab81" : "#ff8a8a");
            app->cells[app->cell_count - 1].spec.is_alert = armed;
        }
        push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        break;
    }
    case SPIRAL_APP_MEDIA: {
        const struct spiral_sys_metrics *sys = store ? &store->sys : NULL;
        bool has_track = (sys && sys->media_title[0]);
        app->cells[0].spec.icon = DS_ICON_MEDIA;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title),
                  has_track ? sys->media_title : "Media");
        safe_copy(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                  (sys && sys->media_status[0]) ? sys->media_status : "Nothing playing");

        push_cell(app, ACELL_ACTION, AACT_MEDIA_PLAY, DS_ICON_PLAY, "Play / Pause", "Toggle track", "#d3a4ff");
        push_cell(app, ACELL_ACTION, AACT_MEDIA_NEXT, DS_ICON_NEXT, "Next", "Skip forward", "#89d2ff");
        push_cell(app, ACELL_ACTION, AACT_MEDIA_PREV, DS_ICON_PREV, "Previous", "Skip back", "#89d2ff");
        push_cell(app, ACELL_ACTION, AACT_MEDIA_VOL_UP, DS_ICON_VOL_UP, "Vol +", "+5%", "#80deae");
        push_cell(app, ACELL_ACTION, AACT_MEDIA_VOL_DOWN, DS_ICON_VOL_DOWN, "Vol -", "-5%", "#ffca79");
        push_cell(app, ACELL_ACTION, AACT_MEDIA_MUTE, DS_ICON_MUTE, "Mute", "Toggle audio", "#f4a6cb");
        push_cell(app, ACELL_ACTION, AACT_EXTERNAL, DS_ICON_TERMINAL, "Player", "Status view", "#bba4ff");
        push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        break;
    }
    case SPIRAL_APP_NETWORK: {
        const struct spiral_sys_metrics *sys = store ? &store->sys : NULL;
        bool up = sys ? sys->net_up : false;
        app->cells[0].spec.icon = DS_ICON_NETWORK;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title), up ? "Online" : "Offline");
        safe_copy(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                  up ? sys->net_ip : "No active link");
        app->cells[0].spec.has_dot = true;
        app->cells[0].spec.dot_ok = up;

        push_cell(app, ACELL_INFO, 0, DS_ICON_NETWORK,
                  (sys && sys->net_name[0]) ? sys->net_name : "offline", "Interface",
                  up ? "#80deae" : cfg->theme.warn_hex);
        app->cells[app->cell_count - 1].spec.has_dot = true;
        app->cells[app->cell_count - 1].spec.dot_ok = up;
        push_cell(app, ACELL_INFO, 0, DS_ICON_WEB,
                  (sys && sys->net_ip[0]) ? sys->net_ip : "No IP", "IPv4", "#7cd9f5");
        push_cell(app, ACELL_INFO, 0, DS_ICON_NETWORK,
                  (sys && sys->bt_on) ? "BT On" : "BT Off", "Bluetooth", "#8cb6ff");
        app->cells[app->cell_count - 1].spec.has_dot = true;
        app->cells[app->cell_count - 1].spec.dot_ok = (sys && sys->bt_on);
        push_cell(app, ACELL_INFO, 0, DS_ICON_TERMINAL, app->sys_host, "Hostname", "#bba4ff");
        push_cell(app, ACELL_INFO, 0, DS_ICON_WEB, app->net_dns, "DNS", "#ffca79");
        push_cell(app, ACELL_ACTION, AACT_EXTERNAL, DS_ICON_TERMINAL, "Details", "Open nmcli", "#89d2ff");
        push_cell(app, ACELL_ACTION, AACT_REFRESH, DS_ICON_REFRESH, "Refresh", "Re-scan links", "#7ee787");
        push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        break;
    }
    case SPIRAL_APP_WEATHER: {
        const struct spiral_sys_metrics *sys = store ? &store->sys : NULL;
        const char *temp = (sys && sys->weather_temp[0]) ? sys->weather_temp : "--°";
        const char *sum = (sys && sys->weather_summary[0]) ? sys->weather_summary : "No forecast";
        app->cells[0].spec.icon = DS_ICON_WEATHER;
        app->cells[0].spec.title_scale = 0.20;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title), temp);
        safe_copy(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline), sum);

        push_cell(app, ACELL_ACTION, AACT_WEATHER_LOC, DS_ICON_WEB, "Location",
                  cfg->weather_location[0] ? cfg->weather_location : "Local", "#7cd9f5");
        push_cell(app, ACELL_ACTION, AACT_WEATHER_FETCH, DS_ICON_REFRESH, "Auto-fetch",
                  !cfg->weather_fetch ? "Off" :
                  spiral_weather_has_location(cfg) ? "On" : "Set a location", "#80deae");
        app->cells[app->cell_count - 1].spec.has_dot = true;
        app->cells[app->cell_count - 1].spec.dot_ok = cfg->weather_fetch;
        app->cells[app->cell_count - 1].spec.muted = !cfg->weather_fetch;
        push_cell(app, ACELL_INFO, 0, DS_ICON_WEATHER, "Forecast", sum, "#7ee787");
        push_cell(app, ACELL_INFO, 0, DS_ICON_FILES, "Cache", cfg->weather_cache_path, "#ffab81");
        app->cells[app->cell_count - 1].spec.is_path = true;
        push_cell(app, ACELL_ACTION, AACT_WEATHER_NOTE, DS_ICON_NOTES, "Set Note", "Update cache", "#ffca79");
        push_cell(app, ACELL_ACTION, AACT_EXTERNAL, DS_ICON_TERMINAL, "Open", "View cache", "#89d2ff");
        push_cell(app, ACELL_ACTION, AACT_REFRESH, DS_ICON_REFRESH, "Refresh", "Re-read file", "#86efd0");
        push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        break;
    }
    case SPIRAL_APP_NOTIFICATIONS: {
        const struct spiral_notify_store *ns = store ? store->notifications : NULL;
        int total = ns ? ns->count : 0;
        if (app->notify_detail) {
            const struct spiral_notification *open = NULL;
            for (int i = 0; i < total && !filtering; i++)
                if (ns->items[i].id == app->notify_detail) open = &ns->items[i];
            if (open) {
                build_notification_detail(app, open);
                break;
            }
            app->notify_detail = 0; /* closed or dismissed meanwhile */
            app->selected_rank = 0;
        }
        app->cells[0].spec.icon = filtering ? DS_ICON_SEARCH : DS_ICON_BELL;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title),
                  filtering ? "Search" : "Inbox");
        if (!filtering) {
            bool dnd = ns && ns->do_not_disturb;
            push_cell(app, ACELL_ACTION, AACT_NOTIFY_DND, DS_ICON_BELL, "Quiet",
                      dnd ? "No popups" : "Popups on", "#bba4ff");
            app->cells[app->cell_count - 1].spec.has_dot = true;
            app->cells[app->cell_count - 1].spec.dot_ok = !dnd;
            push_cell(app, ACELL_ACTION, AACT_NOTIFY_CLEAR, DS_ICON_CLOSE, "Clear",
                      "Dismiss all", "#ffab81");
        }
        for (int i = 0; i < total; i++) {
            const struct spiral_notification *n = &ns->items[i];
            if (!matches_query(n->summary, n->app, app->search_query) &&
                !matches_query(n->body, n->app, app->search_query)) continue;
            app->match_count++;
            if (app->cell_count >= SPIRAL_MAX_CELLS - (filtering ? 0 : 1)) continue;
            char when[32], sub[SPIRAL_STR_MED];
            notification_when(n->when, when, sizeof(when));
            snprintf(sub, sizeof(sub), "%s · %s", n->app[0] ? n->app : "App", when);
            push_cell(app, ACELL_NOTIFICATION, (int)n->id, DS_ICON_BELL, n->summary, sub, "#ffd76e");
            struct spiral_tile_spec *sp = &app->cells[app->cell_count - 1].spec;
            sp->is_alert = n->critical;
            sp->muted = n->read; /* a status dot would sit on the preview text */
            safe_copy(sp->preview_text, sizeof(sp->preview_text), n->body);
        }
        if (filtering) {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     app->match_count ? "%zu match%s" : "No matches",
                     app->match_count, app->match_count == 1 ? "" : "es");
        } else {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     total ? "%d waiting" : "All clear", total);
            push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        }
        break;
    }
    case SPIRAL_APP_NOTES: {
        app->cells[0].spec.icon = filtering ? DS_ICON_SEARCH : DS_ICON_NOTES;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title), filtering ? "Search" : "Notes");
        if (!filtering) {
            push_cell(app, ACELL_ACTION, AACT_ADD_NOTE, DS_ICON_PLUS, "Add Note", "New task", "#7ee787");
        }
        for (size_t i = 0; i < app->line_count; i++) {
            const char *disp = note_display_text(app->lines[i]);
            bool done = note_is_done(app->lines[i]);
            if (!matches_query(disp, done ? "done" : "open", app->search_query)) continue;
            app->match_count++;
            if (app->cell_count < SPIRAL_MAX_CELLS - (filtering ? 0 : 1)) {
                push_cell(app, ACELL_NOTE, (int)i, done ? DS_ICON_CHECK : DS_ICON_NOTES,
                          disp, done ? "Done" : "Open", "#ffca79");
                struct spiral_tile_spec *sp = &app->cells[app->cell_count - 1].spec;
                sp->has_dot = true;
                sp->dot_ok = done;
                sp->muted = done;
            }
        }
        if (filtering) {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     app->match_count ? "%zu match%s" : "No matches",
                     app->match_count, app->match_count == 1 ? "" : "es");
        } else {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     "%zu task%s · / search", app->line_count, app->line_count == 1 ? "" : "s");
            push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        }
        break;
    }
    case SPIRAL_APP_WEB: {
        app->cells[0].spec.icon = filtering ? DS_ICON_SEARCH : DS_ICON_WEB;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title), filtering ? "Search" : "Web");
        if (!filtering) {
            push_cell(app, ACELL_ACTION, AACT_WEB_BROWSER, DS_ICON_WEB, "Browser", "Open web", "#7cd9f5");
            push_cell(app, ACELL_ACTION, AACT_WEB_ADD, DS_ICON_PLUS, "Add", "New bookmark", "#7ee787");
        }
        for (size_t i = 0; i < app->line_count; i++) {
            const char *url = app->lines[i];
            if (!matches_query(url, "bookmark", app->search_query)) continue;
            app->match_count++;
            if (app->cell_count < SPIRAL_MAX_CELLS - (filtering ? 0 : 1)) {
                const char *title = url;
                if (strncmp(title, "https://", 8) == 0) title += 8;
                else if (strncmp(title, "http://", 7) == 0) title += 7;
                push_cell(app, ACELL_BOOKMARK, (int)i, DS_ICON_WEB, title, "Open URL", "#7cd9f5");
            }
        }
        if (filtering) {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     app->match_count ? "%zu match%s" : "No matches",
                     app->match_count, app->match_count == 1 ? "" : "es");
        } else {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     "%zu saved · / search", app->line_count);
            push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        }
        break;
    }
    case SPIRAL_APP_FILES: {
        bool pick = app->files_pick_wallpaper;
        app->cells[0].spec.icon = filtering ? DS_ICON_SEARCH : DS_ICON_FILES;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title),
                  filtering ? "Search" : (pick ? "Wallpaper" : basename_ptr(app->files_cwd)));
        if (!filtering) {
            push_cell(app, ACELL_ACTION, AACT_FILES_UP, DS_ICON_UP_DIR, "Up",
                      strcmp(app->files_cwd, "/") == 0 ? "At root" : "Parent folder", "#ffab81");
            push_cell(app, ACELL_ACTION, AACT_FILES_HIDDEN, DS_ICON_SETTINGS, "Hidden",
                      app->files_show_hidden ? "Shown" : "Hidden", "#94b8ff");
            app->cells[app->cell_count - 1].spec.has_dot = true;
            app->cells[app->cell_count - 1].spec.dot_ok = app->files_show_hidden;
            app->cells[app->cell_count - 1].spec.muted = !app->files_show_hidden;
            if (pick && cfg->theme.wallpaper_path[0]) {
                push_cell(app, ACELL_ACTION, AACT_FILES_CLEAR_WALL, DS_ICON_CLOSE,
                          "Clear", "No wallpaper", "#ff8d8d");
            }
        }
        size_t shown_imgs = 0;
        for (size_t i = 0; i < app->file_count; i++) {
            const struct spiral_file_entry *fe = &app->files[i];
            bool is_img = !fe->is_dir && spiral_is_image_file(fe->name);
            bool is_vid = !fe->is_dir && spiral_is_video_file(fe->name);
            if (pick && !fe->is_dir && !is_img) continue;
            if (!matches_query(fe->name,
                               fe->is_dir ? "folder dir" : (is_img ? "image wallpaper" : (is_vid ? "video media" : "file")),
                               app->search_query)) continue;
            app->match_count++;
            if (is_img) shown_imgs++;
            if (app->cell_count < SPIRAL_MAX_CELLS - (filtering ? 0 : 1)) {
                char full[SPIRAL_STR_LONG];
                if (!file_path(app, fe->name, full, sizeof(full))) continue;
                char snippet[192] = "";
                bool has_text = false;
                if (!fe->is_dir && !is_img && !is_vid && !pick) {
                    has_text = spiral_read_text_preview(full, snippet, sizeof(snippet));
                }
                const char *sub = fe->is_dir ? "Folder" :
                                  pick ? "Select" :
                                  is_img ? "Image · + wall" :
                                  is_vid ? "Video" :
                                  has_text ? "Text" : "File";
                const char *accent = fe->is_dir ? "#ffab81" :
                                     is_img ? "#d3a4ff" :
                                     is_vid ? "#b79dff" : "#89d2ff";
                push_cell(app, ACELL_FILE, (int)i, fe->is_dir ? DS_ICON_FILES : DS_ICON_FILE,
                          fe->name, sub, accent);
                struct spiral_tile_spec *sp = &app->cells[app->cell_count - 1].spec;
                if (is_img || (!pick && is_vid)) {
                    safe_copy(sp->thumb_path, sizeof(sp->thumb_path), full);
                } else if (has_text) {
                    safe_copy(sp->preview_text, sizeof(sp->preview_text), snippet);
                }
            }
        }
        if (filtering) {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     app->match_count ? "%zu match%s" : "No matches",
                     app->match_count, app->match_count == 1 ? "" : "es");
        } else {
            if (pick) {
                snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                         "%s · %zu img", basename_ptr(app->files_cwd), shown_imgs);
            } else {
                snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                         "%zu item%s", app->file_count, app->file_count == 1 ? "" : "s");
            }
            push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK,
                      pick ? "Back" : "Home", pick ? "Settings" : "Return", "#89d2ff");
        }
        break;
    }
    case SPIRAL_APP_LAUNCHER: {
        app->cells[0].spec.icon = filtering ? DS_ICON_SEARCH : DS_ICON_LAUNCHER;
        safe_copy(app->cells[0].spec.title, sizeof(app->cells[0].spec.title), filtering ? "Search" : "Apps");
        for (size_t i = 0; i < app->app_count; i++) {
            const struct spiral_desktop_entry *de = &app->apps[i];
            if (!matches_query(de->name, de->exec, app->search_query)) continue;
            app->match_count++;
            if (app->cell_count < SPIRAL_MAX_CELLS - (filtering ? 0 : 1)) {
                push_cell(app, ACELL_DESKTOP, (int)i, DS_ICON_LAUNCHER, de->name, "Launch", "#f4a6cb");
                if (de->icon[0]) {
                    spiral_resolve_app_icon(de->icon,
                                            app->cells[app->cell_count - 1].spec.icon_path,
                                            sizeof(app->cells[app->cell_count - 1].spec.icon_path));
                }
            }
        }
        if (filtering) {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     app->match_count ? "%zu match%s" : "No matches",
                     app->match_count, app->match_count == 1 ? "" : "es");
        } else {
            snprintf(app->cells[0].spec.subline, sizeof(app->cells[0].spec.subline),
                     "%zu apps · / search", app->app_count);
            push_cell(app, ACELL_ACTION, AACT_HOME, DS_ICON_BACK, "Home", "Return", "#89d2ff");
        }
        break;
    }
    default:
        break;
    }

    if (app->selected_rank >= app->cell_count) app->selected_rank = 0;
    if (app->selected_rank < 0) app->selected_rank = 0;
}

void spiral_apps_refresh(struct spiral_app_state *app,
                         const struct spiral_config *cfg,
                         const struct spiral_widget_store *store) {
    if (!app || !cfg || app->kind == SPIRAL_APP_NONE) return;
    switch (app->kind) {
    case SPIRAL_APP_SYSTEM:
    case SPIRAL_APP_NETWORK:
        read_sys_extras(app);
        break;
    case SPIRAL_APP_NOTES:
        load_lines(cfg->notes_path, app->lines, &app->line_count);
        break;
    case SPIRAL_APP_WEB:
        load_lines(cfg->bookmarks_path, app->lines, &app->line_count);
        break;
    case SPIRAL_APP_FILES:
        scan_files(app);
        break;
    case SPIRAL_APP_LAUNCHER:
        scan_desktop_apps(app);
        break;
    default:
        break;
    }
    build_cells(app, cfg, store);
}

void spiral_apps_open(struct spiral_app_state *app,
                      enum spiral_app_kind kind,
                      const struct spiral_config *cfg,
                      const struct spiral_widget_store *store) {
    if (!app || !cfg) return;
    bool keep_sw = (kind == SPIRAL_APP_CLOCK);
    bool sw_run = keep_sw && app->sw_running;
    time_t sw_start = keep_sw ? app->sw_start : 0;
    double sw_elapsed = keep_sw ? app->sw_elapsed : 0.0;

    memset(app, 0, sizeof(*app));
    app->kind = kind;
    app->sw_running = sw_run;
    app->sw_start = sw_start;
    app->sw_elapsed = sw_elapsed;
    app->input_target = -1;

    if (kind == SPIRAL_APP_FILES) {
        const char *home = getenv("HOME");
        if (!home || !home[0]) home = "/";
        safe_copy(app->files_home, sizeof(app->files_home), home);
        safe_copy(app->files_cwd, sizeof(app->files_cwd), home);
    }

    spiral_apps_refresh(app, cfg, store);
}

void spiral_apps_open_wallpaper_picker(struct spiral_app_state *app,
                                       const struct spiral_config *cfg,
                                       const struct spiral_widget_store *store) {
    if (!app || !cfg) return;
    spiral_apps_open(app, SPIRAL_APP_FILES, cfg, store);
    app->files_pick_wallpaper = true;

    struct stat st;
    bool set_cwd = false;
    if (cfg->theme.wallpaper_path[0]) {
        char expanded[SPIRAL_STR_LONG];
        char dir[SPIRAL_STR_LONG];
        spiral_expand_path(cfg->theme.wallpaper_path, expanded, sizeof(expanded));
        parent_dir(expanded, dir, sizeof(dir));
        if (dir[0] && stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) {
            safe_copy(app->files_cwd, sizeof(app->files_cwd), dir);
            set_cwd = true;
        }
    }
    if (!set_cwd && app->files_home[0]) {
        char pics[SPIRAL_STR_LONG + 16];
        snprintf(pics, sizeof(pics), "%s/Pictures", app->files_home);
        if (stat(pics, &st) == 0 && S_ISDIR(st.st_mode)) {
            safe_copy(app->files_cwd, sizeof(app->files_cwd), pics);
        }
    }

    scan_files(app);
    build_cells(app, cfg, store);
}

void spiral_apps_show_notification(struct spiral_app_state *app,
                                   const struct spiral_config *cfg,
                                   const struct spiral_widget_store *store,
                                   uint32_t id) {
    if (!app || !cfg || app->kind != SPIRAL_APP_NOTIFICATIONS || !store || !store->notifications)
        return;
    struct spiral_notification *n = spiral_notify_find(store->notifications, id);
    if (!n) return;
    spiral_notify_mark_read(store->notifications, id);
    app->input_mode = AINPUT_NONE;
    app->search_query[0] = '\0';
    app->search_len = 0;
    app->pointer_on_cell = false;
    app->notify_detail = id;
    /* Without actions, rank 1 is Dismiss: don't let a repeated Enter discard it. */
    app->active_is_keyboard = n->has_default_action || n->action_count > 0;
    app->selected_rank = app->active_is_keyboard ? 1 : 0;
    build_cells(app, cfg, store);
}

void spiral_apps_close(struct spiral_app_state *app) {
    if (!app) return;
    app->kind = SPIRAL_APP_NONE;
    app->files_pick_wallpaper = false;
    app->input_mode = AINPUT_NONE;
    app->search_query[0] = '\0';
    app->search_len = 0;
    app->input_buf[0] = '\0';
    app->input_len = 0;
}

void spiral_apps_compute_layout(struct spiral_app_state *app,
                                const struct spiral_config *cfg,
                                int width, int height) {
    if (!app || !cfg) return;
    spiral_layout_ui(&app->layout, app->cell_count, width, height,
                     cfg->cell_size, cfg->cell_shrink, cfg->cell_gap);
}

void spiral_apps_build_screen(const struct spiral_app_state *app,
                              struct spiral_screen_spec *out) {
    if (!app || !out) return;
    memset(out, 0, sizeof(*out));
    out->tile_count = app->cell_count;
    out->selected_rank = app->selected_rank;
    out->active_is_keyboard = app->active_is_keyboard;
    for (int r = 0; r < app->cell_count && r < SPIRAL_MAX_CELLS; r++) {
        out->tiles[r] = app->cells[r].spec;
    }

    if (app->input_mode == AINPUT_SEARCH) {
        out->has_center_input = true;
        out->center_input.icon = DS_ICON_SEARCH;
        safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "Search");
        out->center_input.text = app->search_query;
        out->center_input.placeholder = "Type here…";
        if (!app->search_query[0]) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "Type to hide mismatches");
        } else if (app->match_count == 0) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "No matches · Esc clear");
        } else {
            snprintf(out->center_input.hint, sizeof(out->center_input.hint),
                     "%zu match%s · Enter", app->match_count, app->match_count == 1 ? "" : "es");
        }
    } else if (app->kind == SPIRAL_APP_NOTIFICATIONS && app->notify_detail) {
        const struct spiral_tile_spec *hub = &app->cells[0].spec;
        out->has_center_input = true;
        out->center_input.icon = hub->icon;
        out->center_input.read_only = true;
        out->center_input.text = hub->preview_text;
        safe_copy(out->center_input.heading, sizeof(out->center_input.heading), hub->title);
        safe_copy(out->center_input.hint, sizeof(out->center_input.hint), hub->subline);
    } else if (app->input_mode != AINPUT_NONE) {
        out->has_center_input = true;
        out->center_input.text = app->input_buf;
        out->center_input.placeholder = "Type here…";
        safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "Enter to save · Esc");
        switch (app->input_mode) {
        case AINPUT_ADD_NOTE:
            out->center_input.icon = DS_ICON_NOTES;
            safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "New Note");
            break;
        case AINPUT_EDIT_NOTE:
            out->center_input.icon = DS_ICON_NOTES;
            safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "Edit Note");
            break;
        case AINPUT_ADD_BOOKMARK:
            out->center_input.icon = DS_ICON_WEB;
            safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "Add Bookmark");
            out->center_input.placeholder = "https://…";
            break;
        case AINPUT_WEATHER_LOCATION:
            out->center_input.icon = DS_ICON_WEATHER;
            safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "Location");
            break;
        case AINPUT_WEATHER_NOTE:
            out->center_input.icon = DS_ICON_WEATHER;
            safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "Forecast Note");
            out->center_input.placeholder = "22° Clear";
            break;
        default:
            break;
        }
    }
}

static void focus_top_match(struct spiral_app_state *app) {
    if (app->cell_count > 1) {
        app->selected_rank = 1;
        app->active_is_keyboard = true;
    } else {
        app->selected_rank = 0;
        app->active_is_keyboard = false;
    }
}

void spiral_apps_begin_search(struct spiral_app_state *app) {
    if (!app || app->notify_detail) return;
    app->input_mode = AINPUT_SEARCH;
    app->pointer_on_cell = false;
    focus_top_match(app);
}

void spiral_apps_clear_search(struct spiral_app_state *app,
                              const struct spiral_config *cfg,
                              const struct spiral_widget_store *store) {
    if (!app) return;
    app->input_mode = AINPUT_NONE;
    app->search_query[0] = '\0';
    app->search_len = 0;
    app->selected_rank = 0;
    build_cells(app, cfg, store);
}

void spiral_apps_input_append(struct spiral_app_state *app,
                              const struct spiral_config *cfg,
                              const struct spiral_widget_store *store,
                              const char *utf8) {
    if (!app || !utf8 || !utf8[0]) return;
    size_t add = strlen(utf8);
    if (app->input_mode == AINPUT_SEARCH) {
        if (app->search_len + add >= sizeof(app->search_query)) return;
        memcpy(app->search_query + app->search_len, utf8, add + 1);
        app->search_len += add;
        build_cells(app, cfg, store);
        focus_top_match(app);
    } else if (app->input_mode != AINPUT_NONE) {
        if (app->input_len + add >= sizeof(app->input_buf)) return;
        memcpy(app->input_buf + app->input_len, utf8, add + 1);
        app->input_len += add;
    }
}

void spiral_apps_input_backspace(struct spiral_app_state *app,
                                 const struct spiral_config *cfg,
                                 const struct spiral_widget_store *store) {
    if (!app) return;
    if (app->input_mode == AINPUT_SEARCH) {
        if (!app->search_len) return;
        utf8_pop(app->search_query, &app->search_len);
        build_cells(app, cfg, store);
        focus_top_match(app);
    } else if (app->input_mode != AINPUT_NONE) {
        utf8_pop(app->input_buf, &app->input_len);
    }
}

void spiral_apps_cancel_input(struct spiral_app_state *app) {
    if (!app) return;
    app->input_mode = AINPUT_NONE;
    app->input_buf[0] = '\0';
    app->input_len = 0;
    app->input_target = -1;
}

struct spiral_app_result spiral_apps_commit_input(struct spiral_app_state *app,
                                                  struct spiral_config *cfg,
                                                  const struct spiral_widget_store *store) {
    struct spiral_app_result res = {0};
    if (!app || !cfg) return res;

    enum spiral_app_input_mode mode = app->input_mode;
    if (mode == AINPUT_SEARCH) {
        app->input_mode = AINPUT_NONE;
        if (app->cell_count > 1) {
            app->selected_rank = 1;
            app->active_is_keyboard = true;
        }
        return res;
    }

    char val[SPIRAL_STR_LONG];
    safe_copy(val, sizeof(val), app->input_buf);
    trim_ws(val);

    switch (mode) {
    case AINPUT_ADD_NOTE:
        if (val[0] && app->line_count < SPIRAL_APP_MAX_LINES) {
            safe_copy(app->lines[app->line_count++], SPIRAL_STR_MED, val);
            save_lines(cfg->notes_path, app->lines, app->line_count);
            res.flags |= APP_RES_REFRESH_SYS;
        }
        break;
    case AINPUT_EDIT_NOTE:
        if (app->input_target >= 0 && (size_t)app->input_target < app->line_count && val[0]) {
            bool done = note_is_done(app->lines[app->input_target]);
            snprintf(app->lines[app->input_target], SPIRAL_STR_MED, "%s%.155s",
                     done ? "[x] " : "", val);
            save_lines(cfg->notes_path, app->lines, app->line_count);
            res.flags |= APP_RES_REFRESH_SYS;
        }
        break;
    case AINPUT_ADD_BOOKMARK:
        if (val[0] && app->line_count < SPIRAL_APP_MAX_LINES) {
            safe_copy(app->lines[app->line_count++], SPIRAL_STR_MED, val);
            save_lines(cfg->bookmarks_path, app->lines, app->line_count);
            res.flags |= APP_RES_REFRESH_SYS;
        }
        break;
    case AINPUT_WEATHER_LOCATION:
        safe_copy(cfg->weather_location, sizeof(cfg->weather_location), val);
        spiral_config_save(cfg, NULL);
        res.flags |= APP_RES_CONFIG_CHANGED | APP_RES_REFRESH_SYS;
        break;
    case AINPUT_WEATHER_NOTE:
        if (cfg->weather_cache_path[0]) {
            char line_arr[1][SPIRAL_STR_MED];
            safe_copy(line_arr[0], SPIRAL_STR_MED, val);
            save_lines(cfg->weather_cache_path, line_arr, val[0] ? 1 : 0);
            res.flags |= APP_RES_REFRESH_SYS;
        }
        break;
    default:
        break;
    }

    spiral_apps_cancel_input(app);
    build_cells(app, cfg, store);
    return res;
}

struct spiral_app_result spiral_apps_back(struct spiral_app_state *app,
                                          const struct spiral_config *cfg,
                                          const struct spiral_widget_store *store) {
    struct spiral_app_result res = {0};
    if (!app || !cfg) return res;
    if (app->input_mode == AINPUT_SEARCH || app->search_query[0]) {
        spiral_apps_clear_search(app, cfg, store);
        return res;
    }
    if (app->input_mode != AINPUT_NONE) {
        spiral_apps_cancel_input(app);
        return res;
    }
    if (app->kind == SPIRAL_APP_NOTIFICATIONS && app->notify_detail) {
        uint32_t id = app->notify_detail;
        app->notify_detail = 0;
        app->selected_rank = 0;
        build_cells(app, cfg, store);
        for (int i = 1; i < app->cell_count; i++) {
            if (app->cells[i].kind == ACELL_NOTIFICATION && (uint32_t)app->cells[i].value == id)
                app->selected_rank = i;
        }
        return res;
    }
    if (app->kind == SPIRAL_APP_FILES && strcmp(app->files_cwd, app->files_home) != 0 &&
        strcmp(app->files_cwd, "/") != 0) {
        char next[SPIRAL_STR_LONG];
        parent_dir(app->files_cwd, next, sizeof(next));
        safe_copy(app->files_cwd, sizeof(app->files_cwd), next);
        app->selected_rank = 0;
        scan_files(app);
        build_cells(app, cfg, store);
        return res;
    }
    res.flags |= APP_RES_CLOSE;
    return res;
}

static void remove_line(struct spiral_app_state *app, size_t idx, const char *path) {
    if (idx >= app->line_count) return;
    for (size_t i = idx; i + 1 < app->line_count; i++) {
        safe_copy(app->lines[i], SPIRAL_STR_MED, app->lines[i + 1]);
    }
    app->line_count--;
    save_lines(path, app->lines, app->line_count);
}

struct spiral_app_result spiral_apps_activate_rank(struct spiral_app_state *app,
                                                   struct spiral_config *cfg,
                                                   const struct spiral_widget_store *store,
                                                   int rank) {
    struct spiral_app_result res = {0};
    if (!app || !cfg || rank < 0 || rank >= app->cell_count) return res;
    app->selected_rank = rank;
    struct spiral_app_cell cell = app->cells[rank];

    if (cell.kind == ACELL_HUB) {
        spiral_apps_begin_search(app);
        return res;
    }

    if (cell.kind == ACELL_NOTIFICATION) {
        if (store && store->notifications) {
            spiral_apps_show_notification(app, cfg, store, (uint32_t)cell.value);
            res.flags |= APP_RES_NOTIFY;
        }
        return res;
    }

    time_t pressed_at = time(NULL);
    bool confirmed = cell.kind == ACELL_ACTION && app->confirm_action == cell.value &&
                     pressed_at <= app->confirm_until;
    if (app->confirm_action) {
        app->confirm_action = 0;
        build_cells(app, cfg, store);
    }

    if (cell.kind == ACELL_NOTIFY_ACTION) {
        struct spiral_notify_store *ns = store ? store->notifications : NULL;
        const struct spiral_notification *n = ns ? spiral_notify_find(ns, app->notify_detail) : NULL;
        const char *key = !n ? NULL : cell.value < 0 ? "default" :
                          cell.value < n->action_count ? n->actions[cell.value].key : NULL;
        if (key && spiral_notify_invoke(ns, app->notify_detail, key)) res.flags |= APP_RES_NOTIFY;
        build_cells(app, cfg, store);
        return res;
    }

    if (cell.kind == ACELL_ACTION) {
        switch (cell.value) {
        case AACT_SUSPEND:
            res.flags |= APP_RES_SUSPEND;
            return res;
        case AACT_RESTART:
        case AACT_POWEROFF:
            if (confirmed) {
                res.flags |= cell.value == AACT_RESTART ? APP_RES_REBOOT : APP_RES_POWEROFF;
            } else {
                app->confirm_action = cell.value;
                app->confirm_until = pressed_at + CONFIRM_SEC;
                build_cells(app, cfg, store);
            }
            return res;
        case AACT_LOCK:
            res.flags |= APP_RES_LOCK;
            return res;
        case AACT_NOTIFY_DND:
        case AACT_NOTIFY_CLEAR:
            if (store && store->notifications) {
                if (cell.value == AACT_NOTIFY_DND)
                    store->notifications->do_not_disturb = !store->notifications->do_not_disturb;
                else
                    spiral_notify_clear(store->notifications);
                build_cells(app, cfg, store);
                if (app->selected_rank >= app->cell_count) app->selected_rank = 0;
                res.flags |= APP_RES_NOTIFY;
            }
            return res;
        case AACT_NOTIFY_DISMISS:
            if (store && store->notifications) {
                spiral_notify_close(store->notifications, app->notify_detail, NOTIFY_DISMISSED);
                build_cells(app, cfg, store);
                res.flags |= APP_RES_NOTIFY;
            }
            return res;
        case AACT_NOTIFY_BACK:
            return spiral_apps_back(app, cfg, store);
        case AACT_HOME:
            res.flags |= APP_RES_CLOSE;
            return res;
        case AACT_REFRESH:
            spiral_apps_refresh(app, cfg, store);
            res.flags |= APP_RES_REFRESH_SYS;
            return res;
        case AACT_SW_TOGGLE: {
            time_t now = time(NULL);
            if (app->sw_running) {
                app->sw_elapsed += difftime(now, app->sw_start);
                app->sw_running = false;
            } else {
                app->sw_start = now;
                app->sw_running = true;
            }
            build_cells(app, cfg, store);
            return res;
        }
        case AACT_SW_RESET:
            app->sw_running = false;
            app->sw_elapsed = 0.0;
            build_cells(app, cfg, store);
            return res;
        case AACT_EXTERNAL: {
            enum spiral_widget_kind wk = WIDGET_CUSTOM;
            if (app->kind == SPIRAL_APP_CLOCK) wk = WIDGET_CLOCK;
            else if (app->kind == SPIRAL_APP_SYSTEM) wk = WIDGET_SYSTEM;
            else if (app->kind == SPIRAL_APP_MEDIA) wk = WIDGET_MEDIA;
            else if (app->kind == SPIRAL_APP_NETWORK) wk = WIDGET_NETWORK;
            else if (app->kind == SPIRAL_APP_WEATHER) wk = WIDGET_WEATHER;
            const char *cmd = find_widget_cmd(cfg, wk);
            if (cmd[0]) {
                safe_copy(res.exec_cmd, sizeof(res.exec_cmd), cmd);
                res.flags |= APP_RES_EXEC;
            }
            return res;
        }
        case AACT_ADD_NOTE:
            app->input_mode = AINPUT_ADD_NOTE;
            app->input_buf[0] = '\0';
            app->input_len = 0;
            return res;
        case AACT_MEDIA_PLAY:
            safe_copy(res.exec_cmd, sizeof(res.exec_cmd), SPIRAL_CMD_PLAY);
            res.flags |= APP_RES_EXEC | APP_RES_REFRESH_SYS;
            return res;
        case AACT_MEDIA_NEXT:
            safe_copy(res.exec_cmd, sizeof(res.exec_cmd), SPIRAL_CMD_NEXT);
            res.flags |= APP_RES_EXEC | APP_RES_REFRESH_SYS;
            return res;
        case AACT_MEDIA_PREV:
            safe_copy(res.exec_cmd, sizeof(res.exec_cmd), SPIRAL_CMD_PREV);
            res.flags |= APP_RES_EXEC | APP_RES_REFRESH_SYS;
            return res;
        case AACT_MEDIA_VOL_UP:
            safe_copy(res.exec_cmd, sizeof(res.exec_cmd), SPIRAL_CMD_VOL_UP);
            res.flags |= APP_RES_EXEC;
            return res;
        case AACT_MEDIA_VOL_DOWN:
            safe_copy(res.exec_cmd, sizeof(res.exec_cmd), SPIRAL_CMD_VOL_DOWN);
            res.flags |= APP_RES_EXEC;
            return res;
        case AACT_MEDIA_MUTE:
            safe_copy(res.exec_cmd, sizeof(res.exec_cmd), SPIRAL_CMD_MUTE);
            res.flags |= APP_RES_EXEC;
            return res;
        case AACT_FILES_UP: {
            char next[SPIRAL_STR_LONG];
            parent_dir(app->files_cwd, next, sizeof(next));
            safe_copy(app->files_cwd, sizeof(app->files_cwd), next);
            app->selected_rank = 0;
            scan_files(app);
            build_cells(app, cfg, store);
            return res;
        }
        case AACT_FILES_HIDDEN:
            app->files_show_hidden = !app->files_show_hidden;
            scan_files(app);
            build_cells(app, cfg, store);
            return res;
        case AACT_FILES_CLEAR_WALL:
            cfg->theme.wallpaper_path[0] = '\0';
            spiral_config_save(cfg, NULL);
            res.flags |= APP_RES_CONFIG_CHANGED | APP_RES_CLOSE;
            return res;
        case AACT_WEATHER_LOC:
            app->input_mode = AINPUT_WEATHER_LOCATION;
            safe_copy(app->input_buf, sizeof(app->input_buf), cfg->weather_location);
            app->input_len = strlen(app->input_buf);
            return res;
        case AACT_WEATHER_FETCH:
            cfg->weather_fetch = !cfg->weather_fetch;
            spiral_config_save(cfg, NULL);
            res.flags |= APP_RES_CONFIG_CHANGED | APP_RES_REFRESH_SYS;
            build_cells(app, cfg, store);
            return res;
        case AACT_WEATHER_NOTE:
            app->input_mode = AINPUT_WEATHER_NOTE;
            safe_copy(app->input_buf, sizeof(app->input_buf),
                      (store && store->sys.weather_summary[0] &&
                       strcmp(store->sys.weather_summary, "No forecast") != 0)
                      ? store->sys.weather_summary : "");
            app->input_len = strlen(app->input_buf);
            return res;
        case AACT_WEB_BROWSER: {
            const char *cmd = find_widget_cmd(cfg, WIDGET_WEB);
            if (cmd[0]) {
                safe_copy(res.exec_cmd, sizeof(res.exec_cmd), cmd);
                res.flags |= APP_RES_EXEC;
            }
            return res;
        }
        case AACT_WEB_ADD:
            app->input_mode = AINPUT_ADD_BOOKMARK;
            app->input_buf[0] = '\0';
            app->input_len = 0;
            return res;
        default:
            return res;
        }
    }

    if (cell.kind == ACELL_NOTE && cell.value >= 0 && (size_t)cell.value < app->line_count) {
        app->input_mode = AINPUT_EDIT_NOTE;
        app->input_target = cell.value;
        safe_copy(app->input_buf, sizeof(app->input_buf), note_display_text(app->lines[cell.value]));
        app->input_len = strlen(app->input_buf);
        return res;
    }

    if (cell.kind == ACELL_BOOKMARK && cell.value >= 0 && (size_t)cell.value < app->line_count) {
        safe_copy(res.exec_cmd, sizeof(res.exec_cmd), app->lines[cell.value]);
        res.flags |= APP_RES_EXEC | APP_RES_OPEN;
        return res;
    }

    if (cell.kind == ACELL_FILE && cell.value >= 0 && (size_t)cell.value < app->file_count) {
        const struct spiral_file_entry *fe = &app->files[cell.value];
        char full[SPIRAL_STR_LONG];
        if (!file_path(app, fe->name, full, sizeof(full))) return res;
        if (fe->is_dir) {
            safe_copy(app->files_cwd, sizeof(app->files_cwd), full);
            app->search_query[0] = '\0';
            app->search_len = 0;
            app->selected_rank = 0;
            scan_files(app);
            build_cells(app, cfg, store);
        } else if (app->files_pick_wallpaper && is_image_filename(fe->name)) {
            safe_copy(cfg->theme.wallpaper_path, sizeof(cfg->theme.wallpaper_path), full);
            spiral_config_save(cfg, NULL);
            res.flags |= APP_RES_CONFIG_CHANGED | APP_RES_CLOSE;
        } else {
            safe_copy(res.exec_cmd, sizeof(res.exec_cmd), full);
            res.flags |= APP_RES_EXEC | APP_RES_OPEN;
        }
        return res;
    }

    if (cell.kind == ACELL_DESKTOP && cell.value >= 0 && (size_t)cell.value < app->app_count) {
        safe_copy(res.exec_cmd, sizeof(res.exec_cmd), app->apps[cell.value].exec);
        safe_copy(res.app_name, sizeof(res.app_name), app->apps[cell.value].name);
        res.flags |= APP_RES_EXEC;
        return res;
    }

    return res;
}

bool spiral_is_image_file(const char *name) {
    if (!name) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".jpg") == 0 ||
           strcasecmp(dot, ".jpeg") == 0 || strcasecmp(dot, ".webp") == 0 ||
           strcasecmp(dot, ".bmp") == 0 || strcasecmp(dot, ".gif") == 0;
}

bool spiral_is_video_file(const char *name) {
    if (!name) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".mp4") == 0 || strcasecmp(dot, ".mkv") == 0 ||
           strcasecmp(dot, ".webm") == 0 || strcasecmp(dot, ".mov") == 0 ||
           strcasecmp(dot, ".avi") == 0 || strcasecmp(dot, ".m4v") == 0;
}

static bool is_image_filename(const char *name) {
    return spiral_is_image_file(name);
}

bool spiral_read_text_preview(const char *path, char *out, size_t cap) {
    if (!out || cap < 4) return false;
    out[0] = '\0';
    if (!path || !path[0]) return false;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;

    unsigned char raw[256];
    size_t want = cap - 1;
    if (want > sizeof(raw) - 1) want = sizeof(raw) - 1;
    size_t nr = fread(raw, 1, want, fp);
    fclose(fp);
    if (nr == 0) return false;

    size_t ctrl = 0;
    for (size_t i = 0; i < nr; i++) {
        unsigned char c = raw[i];
        if (c == 0) return false; /* Binary file */
        if (c < 32 && c != '\n' && c != '\r' && c != '\t') ctrl++;
    }
    if (ctrl * 10 > nr) return false;

    size_t pos = 0;
    bool prev_nl = true;
    for (size_t i = 0; i < nr && pos + 1 < cap; i++) {
        unsigned char c = raw[i];
        if (c == '\r') continue;
        if (c == '\t') c = ' ';
        if (c == '\n') {
            if (prev_nl) continue; /* Collapse blank runs for compact preview */
            out[pos++] = '\n';
            prev_nl = true;
        } else {
            out[pos++] = (char)c;
            prev_nl = false;
        }
    }
    while (pos > 0 && isspace((unsigned char)out[pos - 1])) pos--;
    /* Drop a trailing incomplete UTF-8 continuation sequence if truncated mid-codepoint */
    if (pos > 0 && ((unsigned char)out[pos - 1] & 0xc0) == 0xc0) {
        pos--;
    } else if (pos > 0 && ((unsigned char)out[pos - 1] & 0x80) != 0) {
        size_t back = pos;
        while (back > 0 && ((unsigned char)out[back - 1] & 0xc0) == 0x80) back--;
        if (back > 0 && ((unsigned char)out[back - 1] & 0xe0) == 0xc0 && pos - back < 2) pos = back - 1;
        else if (back > 0 && ((unsigned char)out[back - 1] & 0xf0) == 0xe0 && pos - back < 3) pos = back - 1;
        else if (back > 0 && ((unsigned char)out[back - 1] & 0xf8) == 0xf0 && pos - back < 4) pos = back - 1;
    }
    out[pos] = '\0';
    return pos > 0;
}

static bool file_exists_regular(const char *path) {
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool probe_icon_candidates(const char *dir, const char *name, char *out, size_t cap) {
    static const char *EXTS[] = { ".png", ".svg", ".xpm" };
    char cand[SPIRAL_STR_LONG + 128];
    int n = snprintf(cand, sizeof(cand), "%s/%s", dir, name);
    if (n > 0 && (size_t)n < cap && file_exists_regular(cand)) {
        safe_copy(out, cap, cand);
        return true;
    }
    for (size_t e = 0; e < sizeof(EXTS) / sizeof(EXTS[0]); e++) {
        n = snprintf(cand, sizeof(cand), "%s/%s%s", dir, name, EXTS[e]);
        if (n > 0 && (size_t)n < cap && file_exists_regular(cand)) {
            safe_copy(out, cap, cand);
            return true;
        }
    }
    return false;
}

bool spiral_resolve_app_icon(const char *icon_name, char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!icon_name || !icon_name[0]) return false;

    if (icon_name[0] == '/') {
        if (file_exists_regular(icon_name)) {
            safe_copy(out, cap, icon_name);
            return true;
        }
        return false;
    }

    const char *home = getenv("HOME");
    char local_hicolor[SPIRAL_STR_LONG + 64] = "";
    char local_icons[SPIRAL_STR_LONG + 32] = "";
    if (home && home[0]) {
        snprintf(local_hicolor, sizeof(local_hicolor), "%.440s/.local/share/icons/hicolor", home);
        snprintf(local_icons, sizeof(local_icons), "%.440s/.icons/hicolor", home);
    }

    const char *roots[5];
    size_t root_count = 0;
    if (local_hicolor[0]) roots[root_count++] = local_hicolor;
    if (local_icons[0]) roots[root_count++] = local_icons;
    roots[root_count++] = "/usr/share/icons/hicolor";
    roots[root_count++] = "/usr/share/icons/Adwaita";
    roots[root_count++] = "/usr/share/icons/breeze";

    static const char *SIZES[] = {
        "128x128/apps", "256x256/apps", "512x512/apps", "96x96/apps",
        "64x64/apps", "scalable/apps", "48x48/apps", "32x32/apps",
        "128x128/categories", "64x64/categories", "scalable/categories",
        "48x48/places", "scalable/places", "48x48/status"
    };

    /* Prefer crisp high-res PNGs across all roots before falling back to SVG/smaller sizes */
    char dir[SPIRAL_STR_LONG + 128];
    for (size_t s = 0; s < 5; s++) {
        for (size_t r = 0; r < root_count; r++) {
            snprintf(dir, sizeof(dir), "%s/%s", roots[r], SIZES[s]);
            if (probe_icon_candidates(dir, icon_name, out, cap)) return true;
        }
    }
    if (probe_icon_candidates("/usr/share/pixmaps", icon_name, out, cap)) return true;
    for (size_t s = 5; s < sizeof(SIZES) / sizeof(SIZES[0]); s++) {
        for (size_t r = 0; r < root_count; r++) {
            snprintf(dir, sizeof(dir), "%s/%s", roots[r], SIZES[s]);
            if (probe_icon_candidates(dir, icon_name, out, cap)) return true;
        }
    }
    return false;
}

struct spiral_app_result spiral_apps_secondary_rank(struct spiral_app_state *app,
                                                    struct spiral_config *cfg,
                                                    const struct spiral_widget_store *store,
                                                    int rank,
                                                    bool remove_action) {
    struct spiral_app_result res = {0};
    if (!app || !cfg || rank < 0 || rank >= app->cell_count) return res;
    struct spiral_app_cell cell = app->cells[rank];

    if (cell.kind == ACELL_NOTIFICATION) {
        if (store && store->notifications) {
            spiral_notify_close(store->notifications, (uint32_t)cell.value, NOTIFY_DISMISSED);
            build_cells(app, cfg, store);
            if (app->selected_rank >= app->cell_count) app->selected_rank = 0;
            res.flags |= APP_RES_NOTIFY;
        }
    } else if (cell.kind == ACELL_NOTE && cell.value >= 0 && (size_t)cell.value < app->line_count) {
        if (remove_action) {
            remove_line(app, (size_t)cell.value, cfg->notes_path);
        } else {
            bool done = note_is_done(app->lines[cell.value]);
            const char *txt = note_display_text(app->lines[cell.value]);
            char updated[SPIRAL_STR_MED];
            snprintf(updated, sizeof(updated), "%s%s", done ? "" : "[x] ", txt);
            safe_copy(app->lines[cell.value], SPIRAL_STR_MED, updated);
            save_lines(cfg->notes_path, app->lines, app->line_count);
        }
        build_cells(app, cfg, store);
        res.flags |= APP_RES_REFRESH_SYS;
    } else if (cell.kind == ACELL_BOOKMARK && remove_action &&
               cell.value >= 0 && (size_t)cell.value < app->line_count) {
        remove_line(app, (size_t)cell.value, cfg->bookmarks_path);
        build_cells(app, cfg, store);
        res.flags |= APP_RES_REFRESH_SYS;
    } else if (cell.kind == ACELL_FILE && !remove_action &&
               cell.value >= 0 && (size_t)cell.value < app->file_count &&
               !app->files[cell.value].is_dir &&
               is_image_filename(app->files[cell.value].name)) {
        char full[SPIRAL_STR_LONG];
        if (!file_path(app, app->files[cell.value].name, full, sizeof(full))) return res;
        safe_copy(cfg->theme.wallpaper_path, sizeof(cfg->theme.wallpaper_path), full);
        spiral_config_save(cfg, NULL);
        res.flags |= APP_RES_CONFIG_CHANGED;
    }
    return res;
}
