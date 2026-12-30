#ifndef SPIRAL_NOTIFY_H
#define SPIRAL_NOTIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* In-memory store behind the built-in org.freedesktop.Notifications service.
 * Nothing here touches D-Bus, so it is unit-testable. */

#define SPIRAL_NOTIFY_MAX 24
#define SPIRAL_NOTIFY_ACTIONS 4 /* besides "default" */
#define SPIRAL_NOTIFY_KEY 64

enum spiral_notify_close_reason {
    NOTIFY_EXPIRED = 1,
    NOTIFY_DISMISSED = 2,
    NOTIFY_CLOSED_BY_APP = 3
};

struct spiral_notify_action {
    char key[SPIRAL_NOTIFY_KEY]; /* sent back to the sender verbatim */
    char label[48];
};

struct spiral_notification {
    uint32_t id;
    char app[64];
    char summary[160];
    char body[192];
    time_t when;
    bool critical;
    bool has_default_action;
    struct spiral_notify_action actions[SPIRAL_NOTIFY_ACTIONS];
    int action_count;
    char sender[64];  /* unique bus name; empty once it has left */
    bool resident;    /* stays after an action is invoked */
    bool transient;   /* never saved */
    bool read;
    bool restored;    /* from an earlier session: no signals, no actions */
};

/* Events the D-Bus layer still has to signal back to senders. */
struct spiral_notify_event {
    uint32_t id;
    int reason; /* 0 = action invoked, else close reason */
    char key[SPIRAL_NOTIFY_KEY];
    char sender[64];
};

struct spiral_notify_store {
    struct spiral_notification items[SPIRAL_NOTIFY_MAX]; /* newest first */
    int count;
    uint32_t last_id;
    bool do_not_disturb;
    struct spiral_notify_event events[SPIRAL_NOTIFY_MAX * 2];
    int event_count;
    bool dirty; /* history differs from what is on disk */
};

/* Copy at most cap-1 bytes without splitting a UTF-8 sequence. */
void spiral_notify_copy(char *dst, size_t cap, const char *src);
/* Returns the id. A known replaces_id updates that entry in place. */
uint32_t spiral_notify_add(struct spiral_notify_store *s, uint32_t replaces_id,
                           const char *app, const char *summary, const char *body,
                           bool critical, bool has_default_action, time_t now);
struct spiral_notification *spiral_notify_find(struct spiral_notify_store *s, uint32_t id);
bool spiral_notify_close(struct spiral_notify_store *s, uint32_t id, int reason);
/* False if the action cannot be offered (too many, repeated, or key too long). */
bool spiral_notify_add_action(struct spiral_notification *n, const char *key, const char *label);
/* Invoke one of the actions, then dismiss unless resident. */
bool spiral_notify_invoke(struct spiral_notify_store *s, uint32_t id, const char *key);
/* Invoke the default action (if any), then dismiss unless resident and invoked. */
void spiral_notify_activate(struct spiral_notify_store *s, uint32_t id);
/* The sender left the bus, so its actions can no longer be delivered. */
bool spiral_notify_sender_gone(struct spiral_notify_store *s, const char *sender);
void spiral_notify_mark_read(struct spiral_notify_store *s, uint32_t id);
void spiral_notify_clear(struct spiral_notify_store *s);

#endif /* SPIRAL_NOTIFY_H */
