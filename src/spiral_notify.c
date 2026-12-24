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

static void push_event(struct spiral_notify_store *s, uint32_t id, int reason) {
    int cap = (int)(sizeof(s->events) / sizeof(s->events[0]));
    if (s->event_count == cap) {
        memmove(s->events, s->events + 1, (size_t)(cap - 1) * sizeof(s->events[0]));
        s->event_count--;
    }
    s->events[s->event_count++] = (struct spiral_notify_event){ id, reason };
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
    if (!n) {
        if (s->count == SPIRAL_NOTIFY_MAX) {
            push_event(s, s->items[s->count - 1].id, NOTIFY_EXPIRED);
            s->count--;
        }
        memmove(s->items + 1, s->items, (size_t)s->count * sizeof(s->items[0]));
        s->count++;
        n = &s->items[0];
        memset(n, 0, sizeof(*n));
        if (++s->last_id == 0) s->last_id = 1;
        n->id = s->last_id;
    }
    spiral_notify_copy(n->app, sizeof(n->app), app);
    spiral_notify_copy(n->summary, sizeof(n->summary), summary);
    spiral_notify_copy(n->body, sizeof(n->body), body);
    n->critical = critical;
    n->has_default_action = has_default_action;
    n->when = now;
    return n->id;
}

bool spiral_notify_close(struct spiral_notify_store *s, uint32_t id, int reason) {
    for (int i = 0; i < s->count; i++) {
        if (s->items[i].id != id) continue;
        memmove(s->items + i, s->items + i + 1,
                (size_t)(s->count - i - 1) * sizeof(s->items[0]));
        s->count--;
        push_event(s, id, reason);
        return true;
    }
    return false;
}

void spiral_notify_activate(struct spiral_notify_store *s, uint32_t id) {
    struct spiral_notification *n = spiral_notify_find(s, id);
    if (!n) return;
    if (n->has_default_action) push_event(s, id, 0);
    spiral_notify_close(s, id, NOTIFY_DISMISSED);
}

void spiral_notify_clear(struct spiral_notify_store *s) {
    while (s->count > 0) spiral_notify_close(s, s->items[0].id, NOTIFY_DISMISSED);
}
