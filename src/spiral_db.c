#include "spiral_db.h"

#include <json-c/json.h>
#include <sqlite3.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static bool ends_with_ci(const char *s, const char *suf) {
    if (!s || !suf) return false;
    size_t sl = strlen(s), fl = strlen(suf);
    if (sl < fl) return false;
    return strcasecmp(s + sl - fl, suf) == 0;
}

const char *spiral_db_effective_path(const char *cfg_path, char *out, size_t cap) {
    if (!cfg_path || !cfg_path[0] || !out || cap == 0) return NULL;
    if (ends_with_ci(cfg_path, ".json")) {
        const char *slash = strrchr(cfg_path, '/');
        if (slash) {
            size_t dir_len = (size_t)(slash - cfg_path);
            if (dir_len + sizeof("/spiral.db") <= cap) {
                snprintf(out, cap, "%.*s/spiral.db", (int)dir_len, cfg_path);
                return out;
            }
        }
        snprintf(out, cap, "spiral.db");
        return out;
    }
    snprintf(out, cap, "%s", cfg_path);
    return out;
}

static int find_stat_index(const struct spiral_learner *l, const char *id) {
    if (!id) return -1;
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->stats[i].id, id) == 0) return (int)i;
    }
    return -1;
}

static bool init_schema(sqlite3 *db) {
    static const char *DDL =
        "PRAGMA journal_mode = WAL;"
        "PRAGMA synchronous = NORMAL;"
        "CREATE TABLE IF NOT EXISTS meta ("
        "  key TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS widget_stats ("
        "  id TEXT PRIMARY KEY,"
        "  clicks INTEGER NOT NULL DEFAULT 0,"
        "  total_dwell_sec REAL NOT NULL DEFAULT 0,"
        "  dismisses INTEGER NOT NULL DEFAULT 0,"
        "  pinned INTEGER NOT NULL DEFAULT 0,"
        "  ema_interest REAL NOT NULL DEFAULT 0,"
        "  last_used INTEGER NOT NULL DEFAULT 0,"
        "  llm_hint TEXT NOT NULL DEFAULT '',"
        "  hour_hist_json TEXT NOT NULL DEFAULT '[]',"
        "  dow_hist_json TEXT NOT NULL DEFAULT '[]',"
        "  keyword_boost REAL NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS transitions ("
        "  from_id TEXT NOT NULL,"
        "  to_id TEXT NOT NULL,"
        "  count INTEGER NOT NULL DEFAULT 0,"
        "  last_ts INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (from_id, to_id)"
        ");"
        "CREATE TABLE IF NOT EXISTS events ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  ts INTEGER NOT NULL,"
        "  kind TEXT NOT NULL,"
        "  widget_id TEXT NOT NULL,"
        "  note TEXT NOT NULL DEFAULT '',"
        "  value REAL NOT NULL DEFAULT 0,"
        "  app_id TEXT NOT NULL DEFAULT '',"
        "  win_title TEXT NOT NULL DEFAULT '',"
        "  idle_sec INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_events_ts ON events(ts DESC);"
        "CREATE TABLE IF NOT EXISTS search_choices ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  ts INTEGER NOT NULL,"
        "  query TEXT NOT NULL,"
        "  kind TEXT NOT NULL,"
        "  target TEXT NOT NULL,"
        "  title TEXT NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_search_query ON search_choices(query);"
        "CREATE INDEX IF NOT EXISTS idx_search_ts ON search_choices(ts DESC);"
        "CREATE TABLE IF NOT EXISTS app_focus ("
        "  app_id TEXT PRIMARY KEY,"
        "  title TEXT NOT NULL DEFAULT '',"
        "  switches INTEGER NOT NULL DEFAULT 0,"
        "  dwell_sec REAL NOT NULL DEFAULT 0,"
        "  last_ts INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS notifications ("
        "  pos INTEGER PRIMARY KEY,"
        "  id INTEGER NOT NULL,"
        "  app TEXT NOT NULL DEFAULT '',"
        "  summary TEXT NOT NULL DEFAULT '',"
        "  body TEXT NOT NULL DEFAULT '',"
        "  ts INTEGER NOT NULL DEFAULT 0,"
        "  urgency INTEGER NOT NULL DEFAULT 1,"
        "  read INTEGER NOT NULL DEFAULT 0"
        ");";
    char *err = NULL;
    int rc = sqlite3_exec(db, DDL, NULL, NULL, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

static sqlite3 *open_db(const char *db_path) {
    if (!db_path || !db_path[0]) return NULL;
    spiral_ensure_parent_dir(db_path);
    int fd = open(db_path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) return NULL;
    struct stat st;
    bool private_file = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
                        st.st_uid == geteuid() && fchmod(fd, 0600) == 0;
    close(fd);
    if (!private_file) return NULL;
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOFOLLOW, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 3000);
    if (!init_schema(db)) {
        sqlite3_close(db);
        return NULL;
    }
    return db;
}

static void encode_double_array(const double *vals, int count, char *out, size_t cap) {
    struct json_object *arr = json_object_new_array();
    for (int i = 0; i < count; i++) {
        json_object_array_add(arr, json_object_new_double(vals[i]));
    }
    safe_copy(out, cap, json_object_to_json_string_ext(arr, JSON_C_TO_STRING_PLAIN));
    json_object_put(arr);
}

static void decode_double_array(const char *json_str, double *vals, int count) {
    if (!json_str || !json_str[0]) return;
    struct json_object *arr = json_tokener_parse(json_str);
    if (!arr || !json_object_is_type(arr, json_type_array)) {
        if (arr) json_object_put(arr);
        return;
    }
    size_t len = json_object_array_length(arr);
    for (int i = 0; i < count && (size_t)i < len; i++) {
        vals[i] = json_object_get_double(json_object_array_get_idx(arr, (size_t)i));
    }
    json_object_put(arr);
}

static bool import_legacy_json(struct spiral_learner *l, const char *json_path) {
    if (!json_path || !json_path[0]) return false;
    FILE *fp = fopen(json_path, "r");
    if (!fp) return false;

    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 1024) {
        fclose(fp);
        return false;
    }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t nr = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[nr] = '\0';

    struct json_object *root = json_tokener_parse(buf);
    free(buf);
    if (!root) return false;

    struct json_object *j_total = NULL;
    if (json_object_object_get_ex(root, "total_interactions", &j_total)) {
        l->total_interactions = json_object_get_int(j_total);
    }
    struct json_object *j_insight = NULL;
    if (json_object_object_get_ex(root, "last_insight", &j_insight)) {
        safe_copy(l->last_insight, sizeof(l->last_insight), json_object_get_string(j_insight));
    }

    struct json_object *j_widgets = NULL;
    if (json_object_object_get_ex(root, "widgets", &j_widgets) &&
        json_object_is_type(j_widgets, json_type_array)) {
        size_t len = json_object_array_length(j_widgets);
        for (size_t i = 0; i < len; i++) {
            struct json_object *jw = json_object_array_get_idx(j_widgets, i);
            struct json_object *jid = NULL;
            if (!json_object_object_get_ex(jw, "id", &jid)) continue;
            int idx = find_stat_index(l, json_object_get_string(jid));
            if (idx < 0) continue;

            struct spiral_widget_stats *st = &l->stats[idx];
            struct json_object *f = NULL;
            if (json_object_object_get_ex(jw, "clicks", &f)) st->clicks = json_object_get_int(f);
            if (json_object_object_get_ex(jw, "dwell", &f)) st->total_dwell_sec = json_object_get_double(f);
            if (json_object_object_get_ex(jw, "dismisses", &f)) st->dismisses = json_object_get_int(f);
            if (json_object_object_get_ex(jw, "pinned", &f)) st->pinned = json_object_get_int(f);
            if (json_object_object_get_ex(jw, "ema", &f)) st->ema_interest = json_object_get_double(f);
            if (json_object_object_get_ex(jw, "last_used", &f)) st->last_used = (time_t)json_object_get_int64(f);
            if (json_object_object_get_ex(jw, "llm_hint", &f)) {
                safe_copy(st->llm_hint, sizeof(st->llm_hint), json_object_get_string(f));
            }
            if (json_object_object_get_ex(jw, "hour_hist", &f) && json_object_is_type(f, json_type_array)) {
                for (int h = 0; h < 24 && (size_t)h < json_object_array_length(f); h++) {
                    st->hour_hist[h] = json_object_get_double(json_object_array_get_idx(f, (size_t)h));
                }
            }
            if (json_object_object_get_ex(jw, "dow_hist", &f) && json_object_is_type(f, json_type_array)) {
                for (int d = 0; d < 7 && (size_t)d < json_object_array_length(f); d++) {
                    st->dow_hist[d] = json_object_get_double(json_object_array_get_idx(f, (size_t)d));
                }
            }
        }
    }

    json_object_put(root);
    return true;
}

static bool upsert_meta(sqlite3 *db, const char *key, const char *value) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db,
            "INSERT INTO meta (key, value) VALUES (?1, ?2) "
            "ON CONFLICT(key) DO UPDATE SET value = excluded.value;",
            -1, &stmt, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, value ? value : "", -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool spiral_db_load(struct spiral_learner *l, const char *path) {
    if (!l || !path || !path[0]) return false;
    char db_path[SPIRAL_STR_LONG];
    if (!spiral_db_effective_path(path, db_path, sizeof(db_path))) return false;

    sqlite3 *db = open_db(db_path);
    if (!db) return false;

    /* Meta */
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT key, value FROM meta;", -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *k = (const char *)sqlite3_column_text(stmt, 0);
            const char *v = (const char *)sqlite3_column_text(stmt, 1);
            if (!k || !v) continue;
            if (strcmp(k, "total_interactions") == 0) l->total_interactions = atoi(v);
            else if (strcmp(k, "last_insight") == 0) safe_copy(l->last_insight, sizeof(l->last_insight), v);
            else if (strcmp(k, "last_prompt") == 0) safe_copy(l->last_prompt, sizeof(l->last_prompt), v);
            else if (strcmp(k, "last_active_id") == 0) safe_copy(l->last_active_id, sizeof(l->last_active_id), v);
            else if (strcmp(k, "auto_ignored") == 0 && v[0]) {
                char copy[SPIRAL_MAX_AUTO_IGNORED * SPIRAL_STR_SMALL];
                safe_copy(copy, sizeof(copy), v);
                char *tok = strtok(copy, ",");
                while (tok && l->auto_ignored_count < SPIRAL_MAX_AUTO_IGNORED) {
                    if (tok[0]) {
                        safe_copy(l->auto_ignored[l->auto_ignored_count++],
                                  sizeof(l->auto_ignored[0]), tok);
                    }
                    tok = strtok(NULL, ",");
                }
            }
        }
        sqlite3_finalize(stmt);
    }

    /* Widget stats */
    int loaded_widgets = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT id, clicks, total_dwell_sec, dismisses, pinned, ema_interest, "
            "last_used, llm_hint, hour_hist_json, dow_hist_json, keyword_boost "
            "FROM widget_stats;", -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *id = (const char *)sqlite3_column_text(stmt, 0);
            int idx = find_stat_index(l, id);
            if (idx < 0) continue;
            loaded_widgets++;
            struct spiral_widget_stats *st = &l->stats[idx];
            st->clicks = sqlite3_column_int(stmt, 1);
            st->total_dwell_sec = sqlite3_column_double(stmt, 2);
            st->dismisses = sqlite3_column_int(stmt, 3);
            st->pinned = sqlite3_column_int(stmt, 4);
            st->ema_interest = sqlite3_column_double(stmt, 5);
            st->last_used = (time_t)sqlite3_column_int64(stmt, 6);
            safe_copy(st->llm_hint, sizeof(st->llm_hint), (const char *)sqlite3_column_text(stmt, 7));
            decode_double_array((const char *)sqlite3_column_text(stmt, 8), st->hour_hist, 24);
            decode_double_array((const char *)sqlite3_column_text(stmt, 9), st->dow_hist, 7);
            l->keyword_boost[idx] = sqlite3_column_double(stmt, 10);
        }
        sqlite3_finalize(stmt);
    }

    /* Transitions */
    l->transition_count = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT from_id, to_id, count, last_ts FROM transitions "
            "ORDER BY count DESC, last_ts DESC LIMIT ?1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, SPIRAL_MAX_TRANSITIONS);
        while (sqlite3_step(stmt) == SQLITE_ROW && l->transition_count < SPIRAL_MAX_TRANSITIONS) {
            struct spiral_transition *tr = &l->transitions[l->transition_count++];
            safe_copy(tr->from_id, sizeof(tr->from_id), (const char *)sqlite3_column_text(stmt, 0));
            safe_copy(tr->to_id, sizeof(tr->to_id), (const char *)sqlite3_column_text(stmt, 1));
            tr->count = sqlite3_column_int(stmt, 2);
            tr->last_ts = (time_t)sqlite3_column_int64(stmt, 3);
        }
        sqlite3_finalize(stmt);
    }

    /* App focus stats */
    l->app_focus_count = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT app_id, title, switches, dwell_sec, last_ts FROM app_focus "
            "ORDER BY last_ts DESC LIMIT ?1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, SPIRAL_MAX_APP_FOCUS);
        while (sqlite3_step(stmt) == SQLITE_ROW && l->app_focus_count < SPIRAL_MAX_APP_FOCUS) {
            struct spiral_app_focus_stat *af = &l->app_focus[l->app_focus_count++];
            safe_copy(af->app_id, sizeof(af->app_id), (const char *)sqlite3_column_text(stmt, 0));
            safe_copy(af->title, sizeof(af->title), (const char *)sqlite3_column_text(stmt, 1));
            af->switches = sqlite3_column_int(stmt, 2);
            af->dwell_sec = sqlite3_column_double(stmt, 3);
            af->last_ts = (time_t)sqlite3_column_int64(stmt, 4);
        }
        sqlite3_finalize(stmt);
    }

    /* Recent search choices */
    l->search_choice_count = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT ts, query, kind, target, title FROM search_choices "
            "ORDER BY id DESC LIMIT ?1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, SPIRAL_MAX_SEARCH_CHOICES);
        while (sqlite3_step(stmt) == SQLITE_ROW && l->search_choice_count < SPIRAL_MAX_SEARCH_CHOICES) {
            struct spiral_search_choice *sc = &l->search_choices[l->search_choice_count++];
            sc->ts = (time_t)sqlite3_column_int64(stmt, 0);
            safe_copy(sc->query, sizeof(sc->query), (const char *)sqlite3_column_text(stmt, 1));
            safe_copy(sc->kind, sizeof(sc->kind), (const char *)sqlite3_column_text(stmt, 2));
            safe_copy(sc->target, sizeof(sc->target), (const char *)sqlite3_column_text(stmt, 3));
            safe_copy(sc->title, sizeof(sc->title), (const char *)sqlite3_column_text(stmt, 4));
        }
        sqlite3_finalize(stmt);
    }

    /* Recent events loaded oldest -> newest into ring buffer */
    struct spiral_event tmp_ev[SPIRAL_MAX_EVENTS];
    size_t ev_n = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT ts, kind, widget_id, note, value, app_id, win_title, idle_sec FROM events "
            "ORDER BY id DESC LIMIT ?1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, SPIRAL_MAX_EVENTS);
        while (sqlite3_step(stmt) == SQLITE_ROW && ev_n < SPIRAL_MAX_EVENTS) {
            struct spiral_event *ev = &tmp_ev[ev_n++];
            memset(ev, 0, sizeof(*ev));
            ev->ts = (time_t)sqlite3_column_int64(stmt, 0);
            safe_copy(ev->kind, sizeof(ev->kind), (const char *)sqlite3_column_text(stmt, 1));
            safe_copy(ev->widget_id, sizeof(ev->widget_id), (const char *)sqlite3_column_text(stmt, 2));
            safe_copy(ev->note, sizeof(ev->note), (const char *)sqlite3_column_text(stmt, 3));
            ev->value = sqlite3_column_double(stmt, 4);
            safe_copy(ev->app_id, sizeof(ev->app_id), (const char *)sqlite3_column_text(stmt, 5));
            safe_copy(ev->win_title, sizeof(ev->win_title), (const char *)sqlite3_column_text(stmt, 6));
            ev->idle_sec = sqlite3_column_int(stmt, 7);
        }
        sqlite3_finalize(stmt);
    }
    l->event_head = 0;
    l->event_count = 0;
    for (size_t i = ev_n; i > 0; i--) {
        l->events[l->event_head] = tmp_ev[i - 1];
        l->event_head = (l->event_head + 1) % SPIRAL_MAX_EVENTS;
        l->event_count++;
    }

    sqlite3_close(db);

    /* One-time migration if DB is empty and legacy learner.json exists */
    if (loaded_widgets == 0) {
        char legacy[SPIRAL_STR_LONG + 16];
        legacy[0] = '\0';
        if (ends_with_ci(path, ".json")) {
            safe_copy(legacy, sizeof(legacy), path);
        } else {
            const char *slash = strrchr(db_path, '/');
            if (slash) {
                size_t dir_len = (size_t)(slash - db_path);
                snprintf(legacy, sizeof(legacy), "%.*s/learner.json", (int)dir_len, db_path);
            }
        }
        if (legacy[0] && import_legacy_json(l, legacy)) {
            spiral_db_save(l, db_path);
        }
    }

    l->dirty = false;
    return true;
}

bool spiral_db_save(struct spiral_learner *l, const char *path) {
    if (!l || !path || !path[0]) return false;
    char db_path[SPIRAL_STR_LONG];
    if (!spiral_db_effective_path(path, db_path, sizeof(db_path))) return false;

    sqlite3 *db = open_db(db_path);
    if (!db) return false;

    if (sqlite3_exec(db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }

    bool ok = true;
    char num[32];
    snprintf(num, sizeof(num), "%d", l->total_interactions);
    ok = ok && upsert_meta(db, "total_interactions", num);
    ok = ok && upsert_meta(db, "last_insight", l->last_insight);
    ok = ok && upsert_meta(db, "last_prompt", l->last_prompt);
    ok = ok && upsert_meta(db, "last_active_id", l->last_active_id);
    char ignored_buf[SPIRAL_MAX_AUTO_IGNORED * SPIRAL_STR_SMALL];
    ignored_buf[0] = '\0';
    size_t ipos = 0;
    for (size_t i = 0; i < l->auto_ignored_count && ipos + 1 < sizeof(ignored_buf); i++) {
        int w = snprintf(ignored_buf + ipos, sizeof(ignored_buf) - ipos,
                         "%s%s", i ? "," : "", l->auto_ignored[i]);
        if (w > 0) ipos += (size_t)w;
    }
    ok = ok && upsert_meta(db, "auto_ignored", ignored_buf);

    sqlite3_stmt *stmt = NULL;
    if (ok && sqlite3_prepare_v2(db,
            "INSERT INTO widget_stats "
            "(id, clicks, total_dwell_sec, dismisses, pinned, ema_interest, "
            " last_used, llm_hint, hour_hist_json, dow_hist_json, keyword_boost) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11) "
            "ON CONFLICT(id) DO UPDATE SET "
            " clicks=excluded.clicks, total_dwell_sec=excluded.total_dwell_sec, "
            " dismisses=excluded.dismisses, pinned=excluded.pinned, "
            " ema_interest=excluded.ema_interest, last_used=excluded.last_used, "
            " llm_hint=excluded.llm_hint, hour_hist_json=excluded.hour_hist_json, "
            " dow_hist_json=excluded.dow_hist_json, keyword_boost=excluded.keyword_boost;",
            -1, &stmt, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < l->count && ok; i++) {
            const struct spiral_widget_stats *st = &l->stats[i];
            char hh[512], dh[256];
            encode_double_array(st->hour_hist, 24, hh, sizeof(hh));
            encode_double_array(st->dow_hist, 7, dh, sizeof(dh));
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
            sqlite3_bind_text(stmt, 1, st->id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 2, st->clicks);
            sqlite3_bind_double(stmt, 3, st->total_dwell_sec);
            sqlite3_bind_int(stmt, 4, st->dismisses);
            sqlite3_bind_int(stmt, 5, st->pinned);
            sqlite3_bind_double(stmt, 6, st->ema_interest);
            sqlite3_bind_int64(stmt, 7, (sqlite3_int64)st->last_used);
            sqlite3_bind_text(stmt, 8, st->llm_hint, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 9, hh, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 10, dh, -1, SQLITE_TRANSIENT);
            sqlite3_bind_double(stmt, 11, l->keyword_boost[i]);
            if (sqlite3_step(stmt) != SQLITE_DONE) ok = false;
        }
        sqlite3_finalize(stmt);
    } else if (ok) {
        ok = false;
    }

    if (ok && l->transition_count > 0 && sqlite3_prepare_v2(db,
            "INSERT INTO transitions (from_id, to_id, count, last_ts) "
            "VALUES (?1, ?2, ?3, ?4) "
            "ON CONFLICT(from_id, to_id) DO UPDATE SET "
            " count=excluded.count, last_ts=excluded.last_ts;",
            -1, &stmt, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < l->transition_count && ok; i++) {
            const struct spiral_transition *tr = &l->transitions[i];
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
            sqlite3_bind_text(stmt, 1, tr->from_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, tr->to_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 3, tr->count);
            sqlite3_bind_int64(stmt, 4, (sqlite3_int64)tr->last_ts);
            if (sqlite3_step(stmt) != SQLITE_DONE) ok = false;
        }
        sqlite3_finalize(stmt);
    } else if (ok && l->transition_count > 0) {
        ok = false;
    }

    if (ok && l->app_focus_count > 0 && sqlite3_prepare_v2(db,
            "INSERT INTO app_focus (app_id, title, switches, dwell_sec, last_ts) "
            "VALUES (?1, ?2, ?3, ?4, ?5) "
            "ON CONFLICT(app_id) DO UPDATE SET "
            " title=excluded.title, switches=excluded.switches, "
            " dwell_sec=excluded.dwell_sec, last_ts=excluded.last_ts;",
            -1, &stmt, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < l->app_focus_count && ok; i++) {
            const struct spiral_app_focus_stat *af = &l->app_focus[i];
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
            sqlite3_bind_text(stmt, 1, af->app_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, af->title, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 3, af->switches);
            sqlite3_bind_double(stmt, 4, af->dwell_sec);
            sqlite3_bind_int64(stmt, 5, (sqlite3_int64)af->last_ts);
            if (sqlite3_step(stmt) != SQLITE_DONE) ok = false;
        }
        sqlite3_finalize(stmt);
    } else if (ok && l->app_focus_count > 0) {
        ok = false;
    }

    if (ok && l->pending_event_count > 0 && sqlite3_prepare_v2(db,
            "INSERT INTO events (ts, kind, widget_id, note, value, app_id, win_title, idle_sec) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);",
            -1, &stmt, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < l->pending_event_count && ok; i++) {
            const struct spiral_event *ev = &l->pending_events[i];
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
            sqlite3_bind_int64(stmt, 1, (sqlite3_int64)ev->ts);
            sqlite3_bind_text(stmt, 2, ev->kind, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 3, ev->widget_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, ev->note, -1, SQLITE_TRANSIENT);
            sqlite3_bind_double(stmt, 5, ev->value);
            sqlite3_bind_text(stmt, 6, ev->app_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 7, ev->win_title, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 8, ev->idle_sec);
            if (sqlite3_step(stmt) != SQLITE_DONE) ok = false;
        }
        sqlite3_finalize(stmt);
        /* Keep events table compact */
        sqlite3_exec(db,
            "DELETE FROM events WHERE id NOT IN "
            "(SELECT id FROM events ORDER BY id DESC LIMIT 10000);",
            NULL, NULL, NULL);
    } else if (ok && l->pending_event_count > 0) {
        ok = false;
    }

    if (ok && l->pending_search_count > 0 && sqlite3_prepare_v2(db,
            "INSERT INTO search_choices (ts, query, kind, target, title) "
            "VALUES (?1, ?2, ?3, ?4, ?5);",
            -1, &stmt, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < l->pending_search_count && ok; i++) {
            const struct spiral_search_choice *sc = &l->pending_searches[i];
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
            sqlite3_bind_int64(stmt, 1, (sqlite3_int64)sc->ts);
            sqlite3_bind_text(stmt, 2, sc->query, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 3, sc->kind, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, sc->target, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 5, sc->title, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(stmt) != SQLITE_DONE) ok = false;
        }
        sqlite3_finalize(stmt);
        sqlite3_exec(db,
            "DELETE FROM search_choices WHERE id NOT IN "
            "(SELECT id FROM search_choices ORDER BY id DESC LIMIT 5000);",
            NULL, NULL, NULL);
    } else if (ok && l->pending_search_count > 0) {
        ok = false;
    }

    if (ok && sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) == SQLITE_OK) {
        l->pending_event_count = 0;
        l->pending_search_count = 0;
        l->dirty = false;
    } else {
        sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
        ok = false;
    }

    sqlite3_close(db);
    return ok;
}

bool spiral_db_load_notifications(struct spiral_notify_store *s, const char *path) {
    char db_path[SPIRAL_STR_LONG];
    if (!s || !spiral_db_effective_path(path, db_path, sizeof(db_path))) return false;
    sqlite3 *db = open_db(db_path);
    if (!db) return false;

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT value FROM meta WHERE key = 'notify_last_id';",
                           -1, &stmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW)
            s->last_id = (uint32_t)sqlite3_column_int64(stmt, 0);
        sqlite3_finalize(stmt);
    }
    bool ok = sqlite3_prepare_v2(db,
            "SELECT id, app, summary, body, ts, urgency, read FROM notifications "
            "ORDER BY pos LIMIT ?1;", -1, &stmt, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int(stmt, 1, SPIRAL_NOTIFY_MAX);
        s->count = 0;
        while (s->count < SPIRAL_NOTIFY_MAX && sqlite3_step(stmt) == SQLITE_ROW) {
            sqlite3_int64 id = sqlite3_column_int64(stmt, 0);
            if (id <= 0 || id >= UINT32_MAX || spiral_notify_find(s, (uint32_t)id)) continue;
            struct spiral_notification *n = &s->items[s->count++];
            memset(n, 0, sizeof(*n));
            n->id = (uint32_t)id;
            spiral_notify_copy(n->app, sizeof(n->app), (const char *)sqlite3_column_text(stmt, 1));
            spiral_notify_copy(n->summary, sizeof(n->summary), (const char *)sqlite3_column_text(stmt, 2));
            spiral_notify_copy(n->body, sizeof(n->body), (const char *)sqlite3_column_text(stmt, 3));
            n->when = (time_t)sqlite3_column_int64(stmt, 4);
            n->critical = sqlite3_column_int(stmt, 5) >= 2;
            n->read = sqlite3_column_int(stmt, 6) != 0;
            n->restored = true;
            if (n->id > s->last_id) s->last_id = n->id;
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    s->dirty = false;
    return ok;
}

bool spiral_db_save_notifications(struct spiral_notify_store *s, const char *path, bool keep) {
    char db_path[SPIRAL_STR_LONG];
    if (!s || !spiral_db_effective_path(path, db_path, sizeof(db_path))) return false;
    sqlite3 *db = open_db(db_path);
    if (!db) return false;

    /* Dismissed messages should not linger in free pages. */
    bool ok = sqlite3_exec(db, "PRAGMA secure_delete = ON; BEGIN IMMEDIATE;"
                               "DELETE FROM notifications;", NULL, NULL, NULL) == SQLITE_OK;
    char num[16];
    snprintf(num, sizeof(num), "%u", s->last_id);
    ok = ok && upsert_meta(db, "notify_last_id", num);
    sqlite3_stmt *stmt = NULL;
    ok = ok && sqlite3_prepare_v2(db,
            "INSERT INTO notifications (pos, id, app, summary, body, ts, urgency, read) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);", -1, &stmt, NULL) == SQLITE_OK;
    for (int i = 0; keep && ok && i < s->count; i++) {
        const struct spiral_notification *n = &s->items[i];
        if (n->transient) continue;
        sqlite3_reset(stmt);
        sqlite3_bind_int(stmt, 1, i);
        sqlite3_bind_int64(stmt, 2, (sqlite3_int64)n->id);
        sqlite3_bind_text(stmt, 3, n->app, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 4, n->summary, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 5, n->body, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 6, (sqlite3_int64)n->when);
        sqlite3_bind_int(stmt, 7, n->critical ? 2 : 1);
        sqlite3_bind_int(stmt, 8, n->read);
        ok = sqlite3_step(stmt) == SQLITE_DONE;
    }
    sqlite3_finalize(stmt);
    if (ok) ok = sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) == SQLITE_OK;
    if (ok) s->dirty = false;
    else sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
    sqlite3_close(db);
    return ok;
}
