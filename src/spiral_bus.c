#define _GNU_SOURCE
#include "spiral_compositor.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <wlr/util/log.h>

#define NOTIFY_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"

struct spiral_bus {
    struct spiral_server *server;
    sd_bus *user;
    struct wl_event_source *user_source;
    bool owns_notifications;
    bool dispatching;
};

static int method_notify(sd_bus_message *m, void *data, sd_bus_error *error) {
    struct spiral_bus *bus = data;
    const char *app, *icon, *summary, *body, *key;
    uint32_t replaces;
    bool critical = false, has_default = false;
    int32_t timeout;
    int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
    if (r < 0) return r;

    r = sd_bus_message_enter_container(m, 'a', "s");
    if (r < 0) return r;
    /* actions alternate key, label */
    for (int i = 0; (r = sd_bus_message_read(m, "s", &key)) > 0; i++) {
        if (i % 2 == 0 && strcmp(key, "default") == 0) has_default = true;
    }
    if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;

    r = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
        char type = 0;
        const char *contents = NULL;
        if ((r = sd_bus_message_peek_type(m, &type, &contents)) < 0) return r;
        if (strcmp(key, "urgency") == 0 && contents && strcmp(contents, "y") == 0) {
            uint8_t urgency = 1;
            r = sd_bus_message_read(m, "v", "y", &urgency);
            critical = urgency >= 2;
        } else {
            r = sd_bus_message_skip(m, "v");
        }
        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;
    }
    if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;
    if ((r = sd_bus_message_read(m, "i", &timeout)) < 0) return r;

    struct spiral_server *server = bus->server;
    uint32_t id = spiral_notify_add(&server->notify, replaces, app, summary, body,
                                    critical, has_default, time(NULL));
    r = sd_bus_reply_method_return(m, "u", id);
    spiral_notifications_changed(server, id);
    return r;
}

static int method_close(sd_bus_message *m, void *data, sd_bus_error *error) {
    struct spiral_bus *bus = data;
    uint32_t id;
    int r = sd_bus_message_read(m, "u", &id);
    if (r < 0) return r;
    spiral_notify_close(&bus->server->notify, id, NOTIFY_CLOSED_BY_APP);
    r = sd_bus_reply_method_return(m, "");
    spiral_notifications_changed(bus->server, 0);
    return r;
}

static int method_capabilities(sd_bus_message *m, void *data, sd_bus_error *error) {
    return sd_bus_reply_method_return(m, "as", 3, "actions", "body", "persistence");
}

static int method_information(sd_bus_message *m, void *data, sd_bus_error *error) {
    return sd_bus_reply_method_return(m, "ssss", "Spiral", "Spiral", "0.1", "1.2");
}

static const sd_bus_vtable notify_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", method_notify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", method_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", method_capabilities, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", method_information, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_VTABLE_END
};

/* Send queued signals and process incoming messages. */
void spiral_bus_dispatch(struct spiral_server *server) {
    struct spiral_bus *bus = server->bus;
    if (!bus || bus->dispatching) return; /* handlers call back into us */
    bus->dispatching = true;
    if (bus->owns_notifications) {
        struct spiral_notify_store *store = &server->notify;
        for (int i = 0; i < store->event_count; i++) {
            const struct spiral_notify_event *ev = &store->events[i];
            if (ev->reason == 0)
                sd_bus_emit_signal(bus->user, NOTIFY_PATH, NOTIFY_NAME, "ActionInvoked",
                                   "us", ev->id, "default");
            else
                sd_bus_emit_signal(bus->user, NOTIFY_PATH, NOTIFY_NAME, "NotificationClosed",
                                   "uu", ev->id, (uint32_t)ev->reason);
        }
    }
    server->notify.event_count = 0;

    if (bus->user) {
        int r;
        while ((r = sd_bus_process(bus->user, NULL)) > 0) {}
        if (r < 0) { /* disconnected: stop watching a dead socket */
            if (bus->user_source) wl_event_source_remove(bus->user_source);
            bus->user_source = NULL;
            bus->user = sd_bus_flush_close_unref(bus->user);
        }
    }
    bus->dispatching = false;
}

static int handle_readable(int fd, uint32_t mask, void *data) {
    spiral_bus_dispatch(data);
    return 0;
}

static struct wl_event_source *watch(struct spiral_server *server, sd_bus *bus) {
    return wl_event_loop_add_fd(server->event_loop, sd_bus_get_fd(bus), WL_EVENT_READABLE,
                                handle_readable, server);
}

void spiral_bus_init(struct spiral_server *server) {
    struct spiral_bus *bus = calloc(1, sizeof(*bus));
    if (!bus) return;
    bus->server = server;
    server->bus = bus;

    if (sd_bus_open_user(&bus->user) >= 0) {
        if (sd_bus_add_object_vtable(bus->user, NULL, NOTIFY_PATH, NOTIFY_NAME,
                                     notify_vtable, bus) >= 0 &&
            sd_bus_request_name(bus->user, NOTIFY_NAME, 0) >= 0) {
            bus->owns_notifications = true;
            bus->user_source = watch(server, bus->user);
        } else {
            wlr_log(WLR_INFO, "Another notification service is running; using it");
            bus->user = sd_bus_flush_close_unref(bus->user);
        }
    } else {
        wlr_log(WLR_ERROR, "No session bus; notifications are unavailable");
    }

    spiral_bus_dispatch(server);
}

void spiral_bus_finish(struct spiral_server *server) {
    struct spiral_bus *bus = server->bus;
    if (!bus) return;
    if (bus->user_source) wl_event_source_remove(bus->user_source);
    sd_bus_flush_close_unref(bus->user);
    free(bus);
    server->bus = NULL;
}
