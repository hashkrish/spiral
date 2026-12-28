#include "spiral_llm.h"

#include <curl/curl.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <math.h>

/* Use libcurl's own parser and pass that same parsed URL to the transfer. */
static CURLU *checked_url(const char *endpoint, bool *local) {
    if (!endpoint || !*endpoint) return NULL;
    CURLU *url = curl_url();
    char *scheme = NULL, *host = NULL;
    bool ok = url && curl_url_set(url, CURLUPART_URL, endpoint, CURLU_DISALLOW_USER) == CURLUE_OK &&
              curl_url_get(url, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
              curl_url_get(url, CURLUPART_HOST, &host, 0) == CURLUE_OK;
    *local = ok && (!strcmp(host, "127.0.0.1") || !strcmp(host, "[::1]") ||
                    !strcasecmp(host, "localhost"));
    ok = ok && (!strcasecmp(scheme, "https") || (*local && !strcasecmp(scheme, "http")));
    curl_free(host);
    curl_free(scheme);
    if (!ok) {
        curl_url_cleanup(url);
        return NULL;
    }
    return url;
}

bool spiral_llm_endpoint_allowed(const char *endpoint) {
    bool local;
    CURLU *url = checked_url(endpoint, &local);
    if (!url) return false;
    curl_url_cleanup(url);
    return true;
}

struct mem_buf {
    char *data;
    size_t size;
};

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static size_t write_cb(void *contents, size_t size, size_t nmemb, void *userp) {
    if (size && nmemb > SIZE_MAX / size) return 0;
    size_t realsize = size * nmemb;
    struct mem_buf *mem = (struct mem_buf *)userp;
    if (realsize > SPIRAL_LLM_RESPONSE_LIMIT - mem->size) return 0;
    char *ptr = realloc(mem->data, mem->size + realsize + 1);
    if (!ptr) return 0;
    mem->data = ptr;
    memcpy(mem->data + mem->size, contents, realsize);
    mem->size += realsize;
    mem->data[mem->size] = '\0';
    return realsize;
}

static struct json_object *extract_json_block(const char *text) {
    if (!text) return NULL;
    const char *start = strchr(text, '{');
    const char *end = strrchr(text, '}');
    if (!start || !end || end <= start) return NULL;

    size_t len = (size_t)(end - start + 1);
    char *sub = malloc(len + 1);
    if (!sub) return NULL;
    memcpy(sub, start, len);
    sub[len] = '\0';

    struct json_object *obj = json_tokener_parse(sub);
    free(sub);
    return obj;
}

static void parse_llm_json_payload(const char *content, struct spiral_llm_response *res) {
    struct json_object *parsed = extract_json_block(content);
    if (!parsed) {
        safe_copy(res->insight, sizeof(res->insight), content);
        return;
    }

    struct json_object *j_insight = NULL;
    if (json_object_object_get_ex(parsed, "insight", &j_insight) &&
        json_object_is_type(j_insight, json_type_string)) {
        safe_copy(res->insight, sizeof(res->insight), json_object_get_string(j_insight));
    }

    struct json_object *j_items = NULL;
    if (json_object_object_get_ex(parsed, "priorities", &j_items) &&
        json_object_is_type(j_items, json_type_array)) {
        size_t len = json_object_array_length(j_items);
        for (size_t i = 0; i < len && res->count < SPIRAL_MAX_WIDGETS; i++) {
            struct json_object *it = json_object_array_get_idx(j_items, i);
            struct json_object *jid = NULL, *jscore = NULL, *jhint = NULL;
            if (!json_object_object_get_ex(it, "id", &jid)) continue;
            safe_copy(res->ids[res->count], sizeof(res->ids[0]), json_object_get_string(jid));
            double sc = 0.5;
            if (json_object_object_get_ex(it, "score", &jscore)) {
                sc = json_object_get_double(jscore);
            }
            if (!isfinite(sc) || sc < 0.0) sc = 0.0;
            if (sc > 1.0) sc = 1.0;
            res->scores[res->count] = sc;
            if (json_object_object_get_ex(it, "hint", &jhint) &&
                json_object_is_type(jhint, json_type_string)) {
                safe_copy(res->hints[res->count], sizeof(res->hints[0]), json_object_get_string(jhint));
            } else {
                res->hints[res->count][0] = '\0';
            }
            res->count++;
        }
    }

    json_object_put(parsed);
}

static void execute_llm_request(const struct spiral_llm_config *cfg,
                                const struct spiral_llm_request *req,
                                struct spiral_llm_response *res) {
    memset(res, 0, sizeof(*res));

    if (cfg->provider == LLM_PROVIDER_NONE || cfg->endpoint[0] == '\0') {
        safe_copy(res->status, sizeof(res->status), "Local ML only");
        return;
    }

    bool local = false;
    CURLU *url = checked_url(cfg->endpoint, &local);
    if (!url || strpbrk(cfg->api_key, "\r\n")) {
        curl_url_cleanup(url);
        safe_copy(res->status, sizeof(res->status), "Local ML (unsafe endpoint or key)");
        return;
    }
    CURL *curl = curl_easy_init();
    if (!curl) {
        curl_url_cleanup(url);
        safe_copy(res->error, sizeof(res->error), "curl init failed");
        safe_copy(res->status, sizeof(res->status), "Local ML fallback");
        return;
    }

    struct json_object *payload = json_object_new_object();
    json_object_object_add(payload, "model", json_object_new_string(cfg->model));
    if (cfg->provider == LLM_PROVIDER_OLLAMA) {
        json_object_object_add(payload, "stream", json_object_new_boolean(0));
        json_object_object_add(payload, "format", json_object_new_string("json"));
    }

    struct json_object *msgs = json_object_new_array();
    struct json_object *m_sys = json_object_new_object();
    json_object_object_add(m_sys, "role", json_object_new_string("system"));
    json_object_object_add(m_sys, "content", json_object_new_string(req->system_prompt));
    json_object_array_add(msgs, m_sys);

    struct json_object *m_usr = json_object_new_object();
    json_object_object_add(m_usr, "role", json_object_new_string("user"));
    json_object_object_add(m_usr, "content", json_object_new_string(req->user_prompt));
    json_object_array_add(msgs, m_usr);

    json_object_object_add(payload, "messages", msgs);

    const char *body = json_object_to_json_string(payload);
    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    char auth[SPIRAL_STR_MED + 32];
    if (cfg->api_key[0] != '\0') {
        snprintf(auth, sizeof(auth), "Authorization: Bearer %s", cfg->api_key);
        headers = curl_slist_append(headers, auth);
    }

    struct mem_buf mem = {0};
    curl_easy_setopt(curl, CURLOPT_CURLU, url);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, local ? "http,https" : "https");
    if (local) curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)SPIRAL_LLM_RESPONSE_LIMIT);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&mem);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)(cfg->timeout_ms > 200 ? cfg->timeout_ms : 2500));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 800L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    curl_url_cleanup(url);
    json_object_put(payload);

    if (rc != CURLE_OK || http_code < 200 || http_code >= 300 || !mem.data) {
        safe_copy(res->error, sizeof(res->error),
                  rc != CURLE_OK ? curl_easy_strerror(rc) : "HTTP error");
        safe_copy(res->status, sizeof(res->status), "Local ML (LLM offline)");
        free(mem.data);
        return;
    }

    struct json_object *jroot = json_tokener_parse(mem.data);
    free(mem.data);
    if (!jroot) {
        safe_copy(res->status, sizeof(res->status), "Local ML (bad JSON)");
        return;
    }

    const char *content = NULL;
    struct json_object *jmsg = NULL, *jcontent = NULL, *jchoices = NULL;

    /* Ollama /api/chat format: { "message": { "content": "..." } } */
    if (json_object_object_get_ex(jroot, "message", &jmsg) &&
        json_object_object_get_ex(jmsg, "content", &jcontent)) {
        content = json_object_get_string(jcontent);
    } else if (json_object_object_get_ex(jroot, "choices", &jchoices) &&
               json_object_is_type(jchoices, json_type_array) &&
               json_object_array_length(jchoices) > 0) {
        /* OpenAI /v1/chat/completions format */
        struct json_object *c0 = json_object_array_get_idx(jchoices, 0);
        if (json_object_object_get_ex(c0, "message", &jmsg) &&
            json_object_object_get_ex(jmsg, "content", &jcontent)) {
            content = json_object_get_string(jcontent);
        }
    } else if (json_object_object_get_ex(jroot, "response", &jcontent)) {
        /* Ollama /api/generate fallback */
        content = json_object_get_string(jcontent);
    }

    if (content && content[0]) {
        parse_llm_json_payload(content, res);
        res->ok = true;
        res->online = true;
        snprintf(res->status, sizeof(res->status), "Synced · %.140s", cfg->model);
    } else {
        safe_copy(res->status, sizeof(res->status), "Local ML (empty reply)");
    }

    json_object_put(jroot);
}

static void *llm_worker_main(void *arg) {
    struct spiral_llm_client *client = (struct spiral_llm_client *)arg;

    for (;;) {
        pthread_mutex_lock(&client->mu);
        while (!client->has_pending && !client->stop) {
            pthread_cond_wait(&client->cv, &client->mu);
        }
        if (client->stop) {
            pthread_mutex_unlock(&client->mu);
            break;
        }
        struct spiral_llm_request req = client->pending;
        struct spiral_llm_config cfg = client->cfg;
        unsigned generation = client->config_generation;
        client->has_pending = false;
        client->in_flight = true;
        pthread_mutex_unlock(&client->mu);

        struct spiral_llm_response res;
        execute_llm_request(&cfg, &req, &res);

        res.prompt_id = req.prompt_id;
        pthread_mutex_lock(&client->mu);
        if (!client->stop && generation == client->config_generation &&
            (req.prompt_id || !client->has_result || !client->result.prompt_id)) {
            client->result = res;
            client->has_result = true;
        }
        client->in_flight = false;
        pthread_mutex_unlock(&client->mu);
    }
    return NULL;
}

void spiral_llm_init(struct spiral_llm_client *client, const struct spiral_llm_config *cfg) {
    memset(client, 0, sizeof(*client));
    client->cfg = *cfg;
    pthread_mutex_init(&client->mu, NULL);
    pthread_cond_init(&client->cv, NULL);
    curl_global_init(CURL_GLOBAL_DEFAULT);

    if (cfg->provider != LLM_PROVIDER_NONE) {
        if (pthread_create(&client->thread, NULL, llm_worker_main, client) == 0) {
            client->running = true;
        }
    }
}

void spiral_llm_update_config(struct spiral_llm_client *client, const struct spiral_llm_config *cfg) {
    if (!client || !cfg) return;
    pthread_mutex_lock(&client->mu);
    client->cfg = *cfg;
    client->config_generation++;
    client->has_pending = false;
    client->has_result = false;
    client->stop = cfg->provider == LLM_PROVIDER_NONE;
    pthread_cond_signal(&client->cv);
    pthread_mutex_unlock(&client->mu);

    if (cfg->provider == LLM_PROVIDER_NONE) {
        if (client->running) {
            pthread_join(client->thread, NULL);
            client->running = false;
        }
        return;
    }

    if (!client->running) {
        if (pthread_create(&client->thread, NULL, llm_worker_main, client) == 0) {
            client->running = true;
        }
    }
}

void spiral_llm_destroy(struct spiral_llm_client *client) {
    if (client->running) {
        pthread_mutex_lock(&client->mu);
        client->stop = true;
        pthread_cond_signal(&client->cv);
        pthread_mutex_unlock(&client->mu);
        pthread_join(client->thread, NULL);
        client->running = false;
    }
    pthread_mutex_destroy(&client->mu);
    pthread_cond_destroy(&client->cv);
}

uint64_t spiral_llm_request_sync(struct spiral_llm_client *client,
                             const struct spiral_config *cfg,
                             const struct spiral_learner *learner,
                             const struct spiral_widget_store *widgets,
                             const char *user_message) {
    if (!client->running || cfg->llm.provider == LLM_PROVIDER_NONE) {
        return 0;
    }

    char ctx[512];
    char summary[2048];
    spiral_widgets_format_context(widgets, ctx, sizeof(ctx));
    spiral_learner_format_summary(learner, cfg, summary, sizeof(summary));

    struct spiral_llm_request req;
    memset(&req, 0, sizeof(req));
    safe_copy(req.system_prompt, sizeof(req.system_prompt),
              "You are the ranking engine for Spiral, a Linux window manager whose tiles spiral counter-clockwise "
              "from the center (highest priority) like lowercase 'e'. Reply ONLY with compact JSON: "
              "{\"insight\":\"short status max 60 chars\",\"priorities\":[{\"id\":\"clock\",\"score\":0.85,\"hint\":\"max 28 chars\"}]} "
              "with score in [0.0,1.0] for each widget id. For a greeting or a question without "
              "a ranking preference, put a brief direct reply in insight and leave priorities empty.");

    snprintf(req.user_prompt, sizeof(req.user_prompt),
             "Context: %s\nUser prompt: %s\n%s",
             ctx,
             (user_message && user_message[0]) ? user_message : "(auto time-of-day refresh)",
             summary);

    pthread_mutex_lock(&client->mu);
    if (user_message && user_message[0]) {
        req.prompt_id = ++client->next_prompt_id;
    } else if (client->has_pending && client->pending.prompt_id) {
        pthread_mutex_unlock(&client->mu);
        return 0;
    }
    client->cfg = cfg->llm;
    client->pending = req;
    client->has_pending = true;
    pthread_cond_signal(&client->cv);
    pthread_mutex_unlock(&client->mu);
    return req.prompt_id;
}

bool spiral_llm_poll_result(struct spiral_llm_client *client,
                            struct spiral_llm_response *out) {
    bool got = false;
    pthread_mutex_lock(&client->mu);
    if (client->has_result) {
        *out = client->result;
        client->has_result = false;
        got = true;
    }
    pthread_mutex_unlock(&client->mu);
    return got;
}

bool spiral_llm_is_busy(struct spiral_llm_client *client) {
    bool busy;
    pthread_mutex_lock(&client->mu);
    busy = client->in_flight || client->has_pending;
    pthread_mutex_unlock(&client->mu);
    return busy;
}
