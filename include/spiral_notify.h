#ifndef SPIRAL_NOTIFY_H
#define SPIRAL_NOTIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* In-memory store behind the built-in org.freedesktop.Notifications service.
 * Nothing here touches D-Bus, so it is unit-testable. */

#define SPIRAL_NOTIFY_MAX 24

enum spiral_notify_close_reason {
    NOTIFY_EXPIRED = 1,
    NOTIFY_DISMISSED = 2,
    NOTIFY_CLOSED_BY_APP = 3
};

struct spiral_notification {
    uint32_t id;
    char app[64];
    char summary[160];
    char body[192];
    time_t when;
    bool critical;
    bool has_default_action;
};

/* Events the D-Bus layer still has to signal back to senders. */
struct spiral_notify_event {
    uint32_t id;
    int reason; /* 0 = default action invoked, else close reason */
};

struct spiral_notify_store {
    struct spiral_notification items[SPIRAL_NOTIFY_MAX]; /* newest first */
    int count;
    uint32_t last_id;
    bool do_not_disturb;
    struct spiral_notify_event events[SPIRAL_NOTIFY_MAX * 2];
    int event_count;
};

/* Copy at most cap-1 bytes without splitting a UTF-8 sequence. */
void spiral_notify_copy(char *dst, size_t cap, const char *src);
/* Returns the id. A known replaces_id updates that entry in place. */
uint32_t spiral_notify_add(struct spiral_notify_store *s, uint32_t replaces_id,
                           const char *app, const char *summary, const char *body,
                           bool critical, bool has_default_action, time_t now);
struct spiral_notification *spiral_notify_find(struct spiral_notify_store *s, uint32_t id);
bool spiral_notify_close(struct spiral_notify_store *s, uint32_t id, int reason);
/* Invoke the default action (if any), then dismiss. */
void spiral_notify_activate(struct spiral_notify_store *s, uint32_t id);
void spiral_notify_clear(struct spiral_notify_store *s);

#endif /* SPIRAL_NOTIFY_H */
