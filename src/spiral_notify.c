#include "spiral_notify.h"

#include <string.h>

void spiral_notify_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    size_t len = src ? strlen(src) : 0;
    if (len >= cap) {
        len = cap - 1;
        while (len > 0 && ((unsigned char)src[len] & 0xc0) == 0x80) len--;
    }
    if (len) memcpy(dst, src, len);
    dst[len] = '\0';
}

/* Call while the entry is still in the store. */
static void push_event(struct spiral_notify_store *s, const struct spiral_notification *n,
                       int reason, const char *key) {
    if (n->restored) return; /* its sender belongs to an earlier session */
    int cap = (int)(sizeof(s->events) / sizeof(s->events[0]));
    if (s->event_count == cap) {
        memmove(s->events, s->events + 1, (size_t)(cap - 1) * sizeof(s->events[0]));
        s->event_count--;
    }
    struct spiral_notify_event *ev = &s->events[s->event_count++];
    memset(ev, 0, sizeof(*ev));
    ev->id = n->id;
    ev->reason = reason;
    spiral_notify_copy(ev->key, sizeof(ev->key), key);
    spiral_notify_copy(ev->sender, sizeof(ev->sender), n->sender);
}

struct spiral_notification *spiral_notify_find(struct spiral_notify_store *s, uint32_t id) {
    for (int i = 0; i < s->count; i++) {
        if (s->items[i].id == id) return &s->items[i];
    }
    return NULL;
}

uint32_t spiral_notify_add(struct spiral_notify_store *s, uint32_t replaces_id,
                           const char *app, const char *summary, const char *body,
                           bool critical, bool has_default_action, time_t now) {
    struct spiral_notification *n = replaces_id ? spiral_notify_find(s, replaces_id) : NULL;
    /* A stale id must not let one app overwrite another's saved history. */
    if (n && n->restored) {
        char name[sizeof(n->app)];
        spiral_notify_copy(name, sizeof(name), app);
        if (strcmp(name, n->app) != 0) n = NULL;
    }
    uint32_t id = n ? n->id : 0;
    if (!n) {
        if (s->count == SPIRAL_NOTIFY_MAX) {
            push_event(s, &s->items[s->count - 1], NOTIFY_EXPIRED, "");
            s->count--;
        }
        memmove(s->items + 1, s->items, (size_t)s->count * sizeof(s->items[0]));
        s->count++;
        n = &s->items[0];
        if (++s->last_id == 0 || s->last_id == UINT32_MAX) s->last_id = 1;
        id = s->last_id;
    }
    memset(n, 0, sizeof(*n));
    n->id = id;
    spiral_notify_copy(n->app, sizeof(n->app), app);
    spiral_notify_copy(n->summary, sizeof(n->summary), summary);
    spiral_notify_copy(n->body, sizeof(n->body), body);
    n->critical = critical;
    n->has_default_action = has_default_action;
    n->when = now;
    s->dirty = true;
    return n->id;
}

bool spiral_notify_add_action(struct spiral_notification *n, const char *key, const char *label) {
    if (!n || !key || !key[0] || strlen(key) >= SPIRAL_NOTIFY_KEY ||
        n->action_count >= SPIRAL_NOTIFY_ACTIONS || strcmp(key, "default") == 0)
        return false;
    for (int i = 0; i < n->action_count; i++) {
        if (strcmp(n->actions[i].key, key) == 0) return false;
    }
    struct spiral_notify_action *a = &n->actions[n->action_count++];
    spiral_notify_copy(a->key, sizeof(a->key), key);
    spiral_notify_copy(a->label, sizeof(a->label), label && label[0] ? label : key);
    return true;
}

bool spiral_notify_close(struct spiral_notify_store *s, uint32_t id, int reason) {
    for (int i = 0; i < s->count; i++) {
        if (s->items[i].id != id) continue;
        push_event(s, &s->items[i], reason, "");
        memmove(s->items + i, s->items + i + 1,
                (size_t)(s->count - i - 1) * sizeof(s->items[0]));
        s->count--;
        s->dirty = true;
        return true;
    }
    return false;
}

void spiral_notify_mark_read(struct spiral_notify_store *s, uint32_t id) {
    struct spiral_notification *n = spiral_notify_find(s, id);
    if (!n || n->read) return;
    n->read = true;
    s->dirty = true;
}

static void invoke(struct spiral_notify_store *s, struct spiral_notification *n, const char *key) {
    push_event(s, n, 0, key);
    if (n->resident) spiral_notify_mark_read(s, n->id);
    else spiral_notify_close(s, n->id, NOTIFY_DISMISSED);
}

bool spiral_notify_invoke(struct spiral_notify_store *s, uint32_t id, const char *key) {
    struct spiral_notification *n = spiral_notify_find(s, id);
    if (!n || !key) return false;
    bool offered = n->has_default_action && strcmp(key, "default") == 0;
    for (int i = 0; i < n->action_count && !offered; i++)
        offered = strcmp(n->actions[i].key, key) == 0;
    if (!offered) return false;
    char copy[SPIRAL_NOTIFY_KEY]; /* key may point into the entry being removed */
    spiral_notify_copy(copy, sizeof(copy), key);
    invoke(s, n, copy);
    return true;
}

void spiral_notify_activate(struct spiral_notify_store *s, uint32_t id) {
    struct spiral_notification *n = spiral_notify_find(s, id);
    if (!n) return;
    if (n->has_default_action) invoke(s, n, "default");
    else spiral_notify_close(s, id, NOTIFY_DISMISSED);
}

bool spiral_notify_sender_gone(struct spiral_notify_store *s, const char *sender) {
    bool changed = false;
    if (!sender || !sender[0]) return false;
    for (int i = 0; i < s->count; i++) {
        struct spiral_notification *n = &s->items[i];
        if (strcmp(n->sender, sender) != 0) continue;
        changed |= n->action_count > 0 || n->has_default_action;
        n->action_count = 0;
        n->has_default_action = false;
        n->sender[0] = '\0';
    }
    return changed;
}

void spiral_notify_clear(struct spiral_notify_store *s) {
    while (s->count > 0) spiral_notify_close(s, s->items[0].id, NOTIFY_DISMISSED);
}
