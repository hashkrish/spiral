#include "spiral_weather.h"

#include <ctype.h>
#include <curl/curl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define REFRESH_SEC (30 * 60)
#define RETRY_SEC (5 * 60)

enum { WEATHER_IDLE, WEATHER_RUNNING, WEATHER_DONE };

struct reply {
    char data[512];
    size_t len;
};

bool spiral_weather_has_location(const struct spiral_config *cfg) {
    const char *loc = cfg->weather_location;
    loc += strspn(loc, " \t");
    return *loc && strcasecmp(loc, "Local") != 0;
}

bool spiral_weather_url(const char *location, char *out, size_t cap) {
    char *escaped = curl_easy_escape(NULL, location, 0);
    if (!escaped) return false;
    int n = snprintf(out, cap, "https://wttr.in/%s?format=%%25t+%%25C", escaped);
    curl_free(escaped);
    return n > 0 && (size_t)n < cap;
}

bool spiral_weather_parse(const char *reply, char *out, size_t cap) {
    if (*reply == '+') reply++;
    const char *digit = *reply == '-' ? reply + 1 : reply;
    size_t len = strcspn(reply, "\r\n");
    const char *degree = strstr(reply, "°");
    if (!isdigit((unsigned char)*digit) || !degree || degree >= reply + len || len >= cap)
        return false;
    for (size_t i = 0; i < len; i++) {
        if (iscntrl((unsigned char)reply[i])) return false;
    }
    memcpy(out, reply, len);
    out[len] = '\0';
    return true;
}

static size_t write_cb(void *data, size_t size, size_t nmemb, void *user) {
    struct reply *r = user;
    size_t n = size * nmemb;
    if (n >= sizeof(r->data) - r->len) return 0; /* not the short line we asked for */
    memcpy(r->data + r->len, data, n);
    r->len += n;
    return n;
}

static int progress_cb(void *user, curl_off_t dt, curl_off_t dn, curl_off_t ut, curl_off_t un) {
    (void)dt; (void)dn; (void)ut; (void)un;
    return atomic_load(&((struct spiral_weather *)user)->cancel);
}

static void *fetch_main(void *arg) {
    struct spiral_weather *w = arg;
    struct reply reply = {0};
    char url[SPIRAL_STR_SMALL * 3 + 64];
    CURL *curl = curl_easy_init();
    if (curl && spiral_weather_url(w->location, url, sizeof(url))) {
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "curl"); /* plain text, not HTML */
        curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &reply);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, w);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        if (curl_easy_perform(curl) != CURLE_OK ||
            !spiral_weather_parse(reply.data, w->text, sizeof(w->text)))
            w->text[0] = '\0';
    }
    if (curl) curl_easy_cleanup(curl);
    atomic_store(&w->state, WEATHER_DONE);
    return NULL;
}

static time_t monotonic_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

static bool save_text(const char *path, const char *text) {
    char tmp[SPIRAL_STR_LONG + 16];
    FILE *fp = path[0] ? spiral_atomic_begin(path, tmp, sizeof(tmp)) : NULL;
    if (!fp) return false;
    fprintf(fp, "%s\n", text);
    return spiral_atomic_commit(fp, tmp, path);
}

bool spiral_weather_tick(struct spiral_weather *w, const struct spiral_config *cfg) {
    int state = atomic_load(&w->state);
    if (state == WEATHER_RUNNING) return false;

    bool wanted = cfg->weather_fetch && spiral_weather_has_location(cfg);
    bool same = strcmp(w->location, cfg->weather_location) == 0;
    bool changed = false;
    if (state == WEATHER_DONE) {
        pthread_join(w->thread, NULL);
        atomic_store(&w->state, WEATHER_IDLE);
        w->next_fetch = monotonic_now() + (w->text[0] ? REFRESH_SEC : RETRY_SEC);
        if (wanted && same && w->text[0]) {
            changed = save_text(cfg->weather_cache_path, w->text);
            if (changed) snprintf(w->cached_for, sizeof(w->cached_for), "%s", w->location);
        } else if (wanted && same && w->cached_for[0] && strcmp(w->cached_for, w->location) != 0) {
            /* Do not show the previous place's weather under the new name. */
            changed = unlink(cfg->weather_cache_path) == 0;
            w->cached_for[0] = '\0';
        }
    }
    if (!wanted) {
        w->next_fetch = 0; /* turning it back on fetches right away */
        return changed;
    }
    if (same && w->next_fetch && monotonic_now() < w->next_fetch) return changed;

    snprintf(w->location, sizeof(w->location), "%s", cfg->weather_location);
    w->text[0] = '\0';
    atomic_store(&w->state, WEATHER_RUNNING);
    if (pthread_create(&w->thread, NULL, fetch_main, w) != 0) {
        atomic_store(&w->state, WEATHER_IDLE);
        w->next_fetch = monotonic_now() + RETRY_SEC;
    }
    return changed;
}

void spiral_weather_finish(struct spiral_weather *w) {
    if (atomic_load(&w->state) == WEATHER_IDLE) return;
    atomic_store(&w->cancel, true);
    pthread_join(w->thread, NULL);
    atomic_store(&w->state, WEATHER_IDLE);
}
