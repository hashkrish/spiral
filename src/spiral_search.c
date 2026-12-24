#include "spiral_search.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

static void trim_ws(char *s) {
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
    size_t start = 0;
    while (s[start] && isspace((unsigned char)s[start])) start++;
    if (start > 0) memmove(s, s + start, len - start + 1);
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) return true;
    }
    return false;
}

static bool prefix_ci(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return false;
    if (!hay) return false;
    return strncasecmp(hay, needle, strlen(needle)) == 0;
}

/* All whitespace-separated tokens must match somewhere in haystack. */
static bool match_tokens_ci(const char *hay, const char *query) {
    if (!query || !query[0]) return true;
    char q[SPIRAL_STR_MED];
    safe_copy(q, sizeof(q), query);
    char *save = NULL;
    for (char *tok = strtok_r(q, " \t\r\n", &save); tok; tok = strtok_r(NULL, " \t\r\n", &save)) {
        if (!contains_ci(hay, tok)) return false;
    }
    return true;
}

static int kind_rank(enum spiral_search_kind k) {
    switch (k) {
    case USEARCH_WIDGET:   return 0;
    case USEARCH_APP:      return 1;
    case USEARCH_SETTING:  return 2;
    case USEARCH_NOTE:     return 3;
    case USEARCH_BOOKMARK: return 4;
    case USEARCH_FILE:     return 5;
    default:               return 9;
    }
}

static const char *search_kind_str(enum spiral_search_kind k) {
    switch (k) {
    case USEARCH_WIDGET:   return "widget";
    case USEARCH_APP:      return "app";
    case USEARCH_SETTING:  return "setting";
    case USEARCH_NOTE:     return "note";
    case USEARCH_BOOKMARK: return "bookmark";
    case USEARCH_FILE:     return "file";
    default:               return "other";
    }
}

static int score_item(const struct spiral_universal_search *us,
                      const struct spiral_search_item *it, const char *query,
                      const char *boost_key) {
    int base = kind_rank(it->kind) * 100;
    if (query && query[0]) {
        int bonus = 200;
        if (strcasecmp(it->title, query) == 0) bonus = 0;
        else if (prefix_ci(it->title, query)) bonus = 50;
        else if (contains_ci(it->title, query)) bonus = 100;
        base = bonus + kind_rank(it->kind) * 10;
    }
    if (us && us->learner && boost_key && boost_key[0]) {
        base -= spiral_learner_search_boost(us->learner, search_kind_str(it->kind), boost_key);
    }
    return base;
}

static int cmp_search_item(const void *a, const void *b) {
    const struct spiral_search_item *ia = a;
    const struct spiral_search_item *ib = b;
    if (ia->score != ib->score) return ia->score - ib->score;
    return strcasecmp(ia->title, ib->title);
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

static void load_lines(const char *path, char out[][SPIRAL_STR_MED], size_t max_lines, size_t *out_count) {
    *out_count = 0;
    if (!path || !path[0]) return;
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char buf[SPIRAL_STR_MED];
    while (fgets(buf, sizeof(buf), fp) && *out_count < max_lines) {
        trim_ws(buf);
        if (!buf[0] || buf[0] == '#') continue;
        safe_copy(out[(*out_count)++], SPIRAL_STR_MED, buf);
    }
    fclose(fp);
}

static void scan_desktop_dir(struct spiral_universal_search *us, const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && us->app_count < SPIRAL_SEARCH_MAX_APPS) {
        const char *dot = strrchr(ent->d_name, '.');
        if (!dot || strcmp(dot, ".desktop") != 0) continue;
        char full[SPIRAL_STR_LONG + 128];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        FILE *fp = fopen(full, "r");
        if (!fp) continue;

        bool in_entry = false, hidden = false;
        char name[SPIRAL_STR_SMALL] = "";
        char icon[SPIRAL_STR_SMALL] = "";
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
            } else if (strncmp(line, "Exec=", 5) == 0 && !exec_raw[0]) {
                safe_copy(exec_raw, sizeof(exec_raw), line + 5);
            } else if (strcmp(line, "NoDisplay=true") == 0 || strcmp(line, "Hidden=true") == 0) {
                hidden = true;
            }
        }
        fclose(fp);
        if (hidden || !name[0] || !exec_raw[0]) continue;

        bool dup = false;
        for (size_t i = 0; i < us->app_count; i++) {
            if (strcasecmp(us->apps[i].name, name) == 0) { dup = true; break; }
        }
        if (dup) continue;

        struct spiral_desktop_entry *de = &us->apps[us->app_count++];
        safe_copy(de->name, sizeof(de->name), name);
        safe_copy(de->icon, sizeof(de->icon), icon);
        strip_exec_codes(exec_raw, de->exec, sizeof(de->exec));
    }
    closedir(d);
}

static void scan_home_files(struct spiral_universal_search *us) {
    us->file_count = 0;
    const char *home = getenv("HOME");
    if (!home || !home[0]) {
        us->files_home[0] = '\0';
        return;
    }
    safe_copy(us->files_home, sizeof(us->files_home), home);
    DIR *d = opendir(home);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && us->file_count < SPIRAL_SEARCH_MAX_FILES) {
        if (ent->d_name[0] == '.') continue;
        if (strlen(ent->d_name) >= sizeof(us->files[0].name) || strpbrk(ent->d_name, "\r\n")) continue;
        char full[SPIRAL_STR_LONG];
        int n = snprintf(full, sizeof(full), "%s/%s", home, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        bool is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        struct spiral_file_entry *fe = &us->files[us->file_count++];
        safe_copy(fe->name, sizeof(fe->name), ent->d_name);
        fe->is_dir = is_dir;
    }
    closedir(d);
}

static void rebuild_results(struct spiral_universal_search *us,
                            const struct spiral_config *cfg,
                            const struct spiral_settings *settings) {
    struct spiral_search_item hub;
    memset(&hub, 0, sizeof(hub));
    hub.kind = USEARCH_HUB;
    hub.icon = DS_ICON_SEARCH;
    safe_copy(hub.title, sizeof(hub.title), "Search");
    safe_copy(hub.accent_hex, sizeof(hub.accent_hex), cfg ? cfg->theme.accent_hex : "#86efd0");

    char q[SPIRAL_STR_MED];
    safe_copy(q, sizeof(q), us->query);
    trim_ws(q);

    struct spiral_search_item matches[512];
    size_t mcount = 0;

    /* 1. Widgets (always shown first when query is empty) */
    if (cfg) {
        for (size_t i = 0; i < cfg->widget_count && mcount < 512; i++) {
            const struct spiral_widget_def *w = &cfg->widgets[i];
            if (!w->enabled) continue;
            if (q[0]) {
                char hay[1024];
                snprintf(hay, sizeof(hay), "widget %s %s %s", w->title, w->id, w->app_cmd);
                if (!match_tokens_ci(hay, q)) continue;
            }
            struct spiral_search_item *it = &matches[mcount++];
            memset(it, 0, sizeof(*it));
            it->kind = USEARCH_WIDGET;
            it->value = (int)i;
            it->icon = spiral_ds_icon_for_widget(w->kind);
            safe_copy(it->title, sizeof(it->title), w->title);
            safe_copy(it->subline, sizeof(it->subline), "Widget");
            safe_copy(it->accent_hex, sizeof(it->accent_hex), w->accent_hex);
            it->score = score_item(us, it, q, w->id);
        }
    }

    if (q[0]) {
        /* 2. Installed desktop apps */
        for (size_t i = 0; i < us->app_count && mcount < 512; i++) {
            const struct spiral_desktop_entry *de = &us->apps[i];
            char hay[1024];
            snprintf(hay, sizeof(hay), "app launcher %s %s", de->name, de->exec);
            if (!match_tokens_ci(hay, q)) continue;
            struct spiral_search_item *it = &matches[mcount++];
            memset(it, 0, sizeof(*it));
            it->kind = USEARCH_APP;
            it->value = (int)i;
            it->icon = DS_ICON_LAUNCHER;
            safe_copy(it->title, sizeof(it->title), de->name);
            safe_copy(it->subline, sizeof(it->subline), "App");
            safe_copy(it->target, sizeof(it->target), de->exec);
            safe_copy(it->accent_hex, sizeof(it->accent_hex), "#f0a3c2");
            it->score = score_item(us, it, q, de->exec);
        }

        /* 3. Settings items */
        if (settings) {
            for (size_t i = 0; i < settings->item_count && mcount < 512; i++) {
                const struct spiral_setting_item *si = &settings->items[i];
                char hay[SPIRAL_STR_LONG];
                snprintf(hay, sizeof(hay), "setting %s %s %s %s",
                         si->section, si->key, si->label, si->description);
                if (!match_tokens_ci(hay, q)) continue;
                struct spiral_search_item *it = &matches[mcount++];
                memset(it, 0, sizeof(*it));
                it->kind = USEARCH_SETTING;
                it->value = (int)i;
                it->icon = DS_ICON_SETTINGS;
                if (strncmp(si->section, "Widget: ", 8) == 0) {
                    snprintf(it->title, sizeof(it->title), "%.28s · %.28s", si->section + 8, si->label);
                } else {
                    safe_copy(it->title, sizeof(it->title), si->label);
                }
                snprintf(it->subline, sizeof(it->subline), "Setting · %s", si->section);
                safe_copy(it->target, sizeof(it->target), si->key);
                safe_copy(it->accent_hex, sizeof(it->accent_hex), "#90b5ff");
                it->score = score_item(us, it, q, si->key);
            }
        }

        /* 4. Notes */
        for (size_t i = 0; i < us->note_count && mcount < 512; i++) {
            const char *line = us->notes[i];
            const char *disp = line;
            if (strncmp(line, "[x] ", 4) == 0 || strncmp(line, "[ ] ", 4) == 0) disp = line + 4;
            char hay[SPIRAL_STR_LONG];
            snprintf(hay, sizeof(hay), "note task todo %s", disp);
            if (!match_tokens_ci(hay, q)) continue;
            struct spiral_search_item *it = &matches[mcount++];
            memset(it, 0, sizeof(*it));
            it->kind = USEARCH_NOTE;
            it->value = (int)i;
            it->icon = DS_ICON_NOTES;
            safe_copy(it->title, sizeof(it->title), disp);
            safe_copy(it->subline, sizeof(it->subline),
                      strncmp(line, "[x] ", 4) == 0 ? "Note · done" : "Note");
            safe_copy(it->target, sizeof(it->target), disp);
            safe_copy(it->accent_hex, sizeof(it->accent_hex), "#ffd285");
            it->score = score_item(us, it, q, disp);
        }

        /* 5. Bookmarks / Web */
        for (size_t i = 0; i < us->bookmark_count && mcount < 512; i++) {
            const char *url = us->bookmarks[i];
            char hay[SPIRAL_STR_LONG];
            snprintf(hay, sizeof(hay), "web bookmark link %s", url);
            if (!match_tokens_ci(hay, q)) continue;
            struct spiral_search_item *it = &matches[mcount++];
            memset(it, 0, sizeof(*it));
            it->kind = USEARCH_BOOKMARK;
            it->value = (int)i;
            it->icon = DS_ICON_WEB;
            safe_copy(it->title, sizeof(it->title), url);
            safe_copy(it->subline, sizeof(it->subline), "Bookmark");
            safe_copy(it->target, sizeof(it->target), url);
            safe_copy(it->accent_hex, sizeof(it->accent_hex), "#89d2ff");
            it->score = score_item(us, it, q, url);
        }

        /* 6. Home directory files & folders */
        for (size_t i = 0; i < us->file_count && mcount < 512; i++) {
            const struct spiral_file_entry *fe = &us->files[i];
            char hay[SPIRAL_STR_LONG];
            snprintf(hay, sizeof(hay), "file %s %s", fe->is_dir ? "folder dir" : "", fe->name);
            if (!match_tokens_ci(hay, q)) continue;
            struct spiral_search_item *it = &matches[mcount++];
            memset(it, 0, sizeof(*it));
            it->kind = USEARCH_FILE;
            it->value = (int)i;
            it->is_dir = fe->is_dir;
            int len = snprintf(it->target, sizeof(it->target), "%s/%s", us->files_home, fe->name);
            if (len < 0 || (size_t)len >= sizeof(it->target)) {
                mcount--;
                continue;
            }
            bool is_img = !fe->is_dir && spiral_is_image_file(fe->name);
            bool is_vid = !fe->is_dir && spiral_is_video_file(fe->name);
            bool has_text = false;
            if (is_img || is_vid) {
                safe_copy(it->thumb_path, sizeof(it->thumb_path), it->target);
            } else if (!fe->is_dir) {
                has_text = spiral_read_text_preview(it->target, it->preview_text, sizeof(it->preview_text));
            }
            it->icon = fe->is_dir ? DS_ICON_FILES : DS_ICON_FILE;
            safe_copy(it->title, sizeof(it->title), fe->name);
            safe_copy(it->subline, sizeof(it->subline),
                      fe->is_dir ? "Folder" : is_img ? "Image" : is_vid ? "Video" : has_text ? "Text" : "File");
            safe_copy(it->accent_hex, sizeof(it->accent_hex),
                      fe->is_dir ? "#f7aa7f" : is_img ? "#d3a4ff" : is_vid ? "#b79dff" : "#89d2ff");
            it->score = score_item(us, it, q, it->target);
        }
    }

    if (mcount > 1) {
        qsort(matches, mcount, sizeof(matches[0]), cmp_search_item);
    }

    us->total_matches = q[0] ? mcount : 0;
    size_t max_show = q[0] ? SPIRAL_SEARCH_MAX_RESULTS : 8;
    if (max_show > SPIRAL_MAX_CELLS - 1) max_show = SPIRAL_MAX_CELLS - 1;
    size_t take = mcount < max_show ? mcount : max_show;

    if (!q[0]) {
        safe_copy(hub.subline, sizeof(hub.subline), "Widgets, apps, settings…");
    } else if (mcount == 0) {
        safe_copy(hub.subline, sizeof(hub.subline), "No matches");
    } else if (mcount == 1) {
        safe_copy(hub.subline, sizeof(hub.subline), "1 match");
    } else if (mcount > take) {
        snprintf(hub.subline, sizeof(hub.subline), "%zu matches (top %zu)", mcount, take);
    } else {
        snprintf(hub.subline, sizeof(hub.subline), "%zu matches", mcount);
    }

    us->cells[0] = hub;
    us->cell_count = 1;
    for (size_t i = 0; i < take; i++) {
        us->cells[us->cell_count] = matches[i];
        struct spiral_search_item *dst = &us->cells[us->cell_count];
        if (dst->kind == USEARCH_APP && dst->value >= 0 && (size_t)dst->value < us->app_count) {
            const char *iname = us->apps[dst->value].icon;
            if (iname[0]) spiral_resolve_app_icon(iname, dst->icon_path, sizeof(dst->icon_path));
        }
        us->cell_count++;
    }

    if (us->selected_rank >= us->cell_count) {
        us->selected_rank = us->cell_count > 1 ? 1 : 0;
    }
}

void spiral_search_init(struct spiral_universal_search *us) {
    if (!us) return;
    memset(us, 0, sizeof(*us));
}

void spiral_search_set_learner(struct spiral_universal_search *us,
                               const struct spiral_learner *learner) {
    if (!us) return;
    us->learner = learner;
}

void spiral_search_refresh_sources(struct spiral_universal_search *us,
                                   const struct spiral_config *cfg) {
    if (!us) return;
    us->app_count = 0;
    const char *home = getenv("HOME");
    if (home && home[0]) {
        char local_dir[SPIRAL_STR_LONG + 64];
        snprintf(local_dir, sizeof(local_dir), "%s/.local/share/applications", home);
        scan_desktop_dir(us, local_dir);
    }
    scan_desktop_dir(us, "/usr/share/applications");

    if (cfg) {
        load_lines(cfg->notes_path, us->notes, SPIRAL_SEARCH_MAX_LINES, &us->note_count);
        load_lines(cfg->bookmarks_path, us->bookmarks, SPIRAL_SEARCH_MAX_LINES, &us->bookmark_count);
    } else {
        us->note_count = 0;
        us->bookmark_count = 0;
    }
    scan_home_files(us);
}

static void focus_top_match(struct spiral_universal_search *us) {
    if (us->cell_count > 1) {
        us->selected_rank = 1;
        us->active_is_keyboard = true;
    } else {
        us->selected_rank = 0;
        us->active_is_keyboard = false;
    }
}

void spiral_search_open(struct spiral_universal_search *us,
                        const struct spiral_config *cfg,
                        const struct spiral_settings *settings) {
    if (!us) return;
    us->active = true;
    us->typing = true;
    us->query[0] = '\0';
    us->query_len = 0;
    us->selected_rank = 0;
    us->active_is_keyboard = false;
    us->pointer_on_cell = false;
    spiral_search_refresh_sources(us, cfg);
    rebuild_results(us, cfg, settings);
    focus_top_match(us);
}

void spiral_search_close(struct spiral_universal_search *us) {
    if (!us) return;
    us->active = false;
    us->typing = false;
    us->query[0] = '\0';
    us->query_len = 0;
    us->selected_rank = 0;
    us->cell_count = 0;
    us->total_matches = 0;
}

void spiral_search_set_query(struct spiral_universal_search *us,
                             const struct spiral_config *cfg,
                             const struct spiral_settings *settings,
                             const char *query) {
    if (!us) return;
    safe_copy(us->query, sizeof(us->query), query ? query : "");
    us->query_len = strlen(us->query);
    rebuild_results(us, cfg, settings);
    focus_top_match(us);
}

void spiral_search_append(struct spiral_universal_search *us,
                          const struct spiral_config *cfg,
                          const struct spiral_settings *settings,
                          const char *utf8) {
    if (!us || !utf8 || !utf8[0]) return;
    size_t add = strlen(utf8);
    if (us->query_len + add >= sizeof(us->query)) return;
    memcpy(us->query + us->query_len, utf8, add + 1);
    us->query_len += add;
    rebuild_results(us, cfg, settings);
    focus_top_match(us);
}

void spiral_search_backspace(struct spiral_universal_search *us,
                             const struct spiral_config *cfg,
                             const struct spiral_settings *settings) {
    if (!us || us->query_len == 0) return;
    do {
        us->query_len--;
    } while (us->query_len > 0 && ((unsigned char)us->query[us->query_len] & 0xc0) == 0x80);
    us->query[us->query_len] = '\0';
    rebuild_results(us, cfg, settings);
    focus_top_match(us);
}

void spiral_search_compute_layout(struct spiral_universal_search *us,
                                  const struct spiral_config *cfg,
                                  int width, int height) {
    if (!us || !cfg) return;
    spiral_layout_ui(&us->layout, us->cell_count, width, height,
                     cfg->cell_size, cfg->cell_shrink, cfg->cell_gap);
}

void spiral_search_build_screen(const struct spiral_universal_search *us,
                                struct spiral_screen_spec *out) {
    if (!us || !out) return;
    memset(out, 0, sizeof(*out));
    out->tile_count = us->cell_count;
    out->selected_rank = us->selected_rank;
    out->active_is_keyboard = us->active_is_keyboard;

    for (int r = 0; r < us->cell_count && r < SPIRAL_MAX_CELLS; r++) {
        const struct spiral_search_item *it = &us->cells[r];
        struct spiral_tile_spec *t = &out->tiles[r];
        t->icon = it->icon;
        safe_copy(t->title, sizeof(t->title), it->title);
        safe_copy(t->subline, sizeof(t->subline), it->subline);
        safe_copy(t->accent_hex, sizeof(t->accent_hex), it->accent_hex);
        safe_copy(t->thumb_path, sizeof(t->thumb_path), it->thumb_path);
        safe_copy(t->icon_path, sizeof(t->icon_path), it->icon_path);
        safe_copy(t->preview_text, sizeof(t->preview_text), it->preview_text);
        t->meter = -1.0;
        t->is_path = (it->kind == USEARCH_FILE || it->kind == USEARCH_BOOKMARK);
    }

    if (us->typing) {
        out->has_center_input = true;
        out->center_input.icon = DS_ICON_SEARCH;
        safe_copy(out->center_input.heading, sizeof(out->center_input.heading), "Search");
        out->center_input.text = us->query;
        out->center_input.placeholder = "Apps, settings, notes…";
        if (us->query_len == 0) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "Enter to jump · Esc clear");
        } else if (us->total_matches == 0) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "No matches");
        } else if (us->total_matches == 1) {
            safe_copy(out->center_input.hint, sizeof(out->center_input.hint), "1 match · Enter");
        } else {
            snprintf(out->center_input.hint, sizeof(out->center_input.hint),
                     "%zu matches · Enter", us->total_matches);
        }
    }
}
