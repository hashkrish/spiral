#define _GNU_SOURCE
#include "spiral_compositor.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-login.h>
#include <unistd.h>
#include <wlr/util/log.h>

#define NOTIFY_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"
#define LOGIN_NAME "org.freedesktop.login1"
#define LOGIN_PATH "/org/freedesktop/login1"

struct spiral_bus {
    struct spiral_server *server;
    sd_bus *user;
    sd_bus *system;
    struct wl_event_source *user_source;
    struct wl_event_source *system_source;
    struct wl_event_source *sleep_timer;
    char *session_path;
    int inhibit_fd; /* logind delay lock, held so we can lock before sleeping */
    bool owns_notifications;
    bool dispatching;
};

static int method_notify(sd_bus_message *m, void *data, sd_bus_error *error) {
    struct spiral_bus *bus = data;
    const char *app, *icon, *summary, *body, *key;
    uint32_t replaces;
    bool critical = false, has_default = false, resident = false, transient = false;
    struct spiral_notification parsed = {0};
    const char *label;
    int32_t timeout;
    int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
    if (r < 0) return r;

    r = sd_bus_message_enter_container(m, 'a', "s");
    if (r < 0) return r;
    /* actions alternate key, label */
    while ((r = sd_bus_message_read(m, "s", &key)) > 0) {
        if ((r = sd_bus_message_read(m, "s", &label)) <= 0) break; /* key without label */
        if (strcmp(key, "default") == 0) has_default = true;
        else spiral_notify_add_action(&parsed, key, label);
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
        } else if ((strcmp(key, "resident") == 0 || strcmp(key, "transient") == 0) &&
                   contents && strcmp(contents, "b") == 0) {
            int flag = 0;
            r = sd_bus_message_read(m, "v", "b", &flag);
            if (strcmp(key, "resident") == 0) resident = flag;
            else transient = flag;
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
    struct spiral_notification *n = spiral_notify_find(&server->notify, id);
    if (n) {
        memcpy(n->actions, parsed.actions, sizeof(n->actions));
        n->action_count = parsed.action_count;
        n->resident = resident;
        n->transient = transient;
        spiral_notify_copy(n->sender, sizeof(n->sender), sd_bus_message_get_sender(m));
    }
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
    SD_BUS_SIGNAL("ActivationToken", "us", 0),
    SD_BUS_VTABLE_END
};

static int on_name_owner_changed(sd_bus_message *m, void *data, sd_bus_error *error) {
    struct spiral_bus *bus = data;
    const char *name, *old_owner, *new_owner;
    if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0) return 0;
    if (name[0] != ':' || new_owner[0]) return 0;
    if (spiral_notify_sender_gone(&bus->server->notify, name)) {
        spiral_toast_refresh(bus->server);
        spiral_notifications_changed(bus->server, 0);
    }
    return 0;
}

/* Lets the sender raise its window in response (xdg-activation). */
static void send_activation_token(struct spiral_bus *bus, const struct spiral_notify_event *ev) {
    if (!ev->sender[0]) return;
    const char *token = spiral_issue_activation(bus->server);
    sd_bus_message *m = NULL;
    if (token &&
        sd_bus_message_new_signal(bus->user, &m, NOTIFY_PATH, NOTIFY_NAME, "ActivationToken") >= 0 &&
        sd_bus_message_append(m, "us", ev->id, token) >= 0 &&
        sd_bus_message_set_destination(m, ev->sender) >= 0)
        sd_bus_send(bus->user, m, NULL);
    sd_bus_message_unref(m);
}

/* Send queued signals and process incoming messages. */
void spiral_bus_dispatch(struct spiral_server *server) {
    struct spiral_bus *bus = server->bus;
    if (!bus || bus->dispatching) return; /* handlers call back into us */
    bus->dispatching = true;
    if (bus->owns_notifications) {
        struct spiral_notify_store *store = &server->notify;
        for (int i = 0; i < store->event_count; i++) {
            const struct spiral_notify_event *ev = &store->events[i];
            if (ev->reason == 0) {
                send_activation_token(bus, ev);
                sd_bus_emit_signal(bus->user, NOTIFY_PATH, NOTIFY_NAME, "ActionInvoked",
                                   "us", ev->id, ev->key);
            } else
                sd_bus_emit_signal(bus->user, NOTIFY_PATH, NOTIFY_NAME, "NotificationClosed",
                                   "uu", ev->id, (uint32_t)ev->reason);
        }
    }
    server->notify.event_count = 0;

    sd_bus **buses[] = { &bus->user, &bus->system };
    struct wl_event_source **sources[] = { &bus->user_source, &bus->system_source };
    for (int i = 0; i < 2; i++) {
        if (!*buses[i]) continue;
        int r;
        while ((r = sd_bus_process(*buses[i], NULL)) > 0) {}
        if (r < 0) { /* disconnected: stop watching a dead socket */
            if (*sources[i]) wl_event_source_remove(*sources[i]);
            *sources[i] = NULL;
            *buses[i] = sd_bus_flush_close_unref(*buses[i]);
        }
    }
    bus->dispatching = false;
}

static int handle_readable(int fd, uint32_t mask, void *data) {
    spiral_bus_dispatch(data);
    return 0;
}

static void take_inhibitor(struct spiral_bus *bus) {
    if (bus->inhibit_fd >= 0 || !bus->system) return;
    sd_bus_message *reply = NULL;
    int fd = -1;
    if (sd_bus_call_method(bus->system, LOGIN_NAME, LOGIN_PATH, LOGIN_NAME ".Manager",
                           "Inhibit", NULL, &reply, "ssss", "sleep", "Spiral",
                           "Lock the screen before sleep", "delay") >= 0 &&
        sd_bus_message_read(reply, "h", &fd) >= 0)
        bus->inhibit_fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    sd_bus_message_unref(reply);
}

static void release_inhibitor(struct spiral_bus *bus) {
    if (bus->inhibit_fd >= 0) close(bus->inhibit_fd);
    bus->inhibit_fd = -1;
}

/* The lock screen has had time to reach the display; let the machine sleep. */
static int handle_sleep_timer(void *data) {
    release_inhibitor(data);
    return 0;
}

static int on_prepare_sleep(sd_bus_message *m, void *data, sd_bus_error *error) {
    struct spiral_bus *bus = data;
    int sleeping = 0;
    if (sd_bus_message_read(m, "b", &sleeping) < 0) return 0;
    if (sleeping) {
        spiral_lock(bus->server);
        if (bus->sleep_timer) wl_event_source_timer_update(bus->sleep_timer, 300);
        else release_inhibitor(bus);
    } else {
        bus->server->last_input_ts = time(NULL);
        spiral_power_activity(bus->server);
        take_inhibitor(bus);
    }
    return 0;
}

static int on_lock_signal(sd_bus_message *m, void *data, sd_bus_error *error) {
    struct spiral_bus *bus = data;
    spiral_lock(bus->server);
    return 0;
}

static void watch_session_lock(struct spiral_bus *bus) {
    char *id = NULL;
    const char *session = getenv("XDG_SESSION_ID");
    if (sd_pid_get_session(0, &id) >= 0) session = id;
    sd_bus_message *reply = NULL;
    const char *path = NULL;
    if (session &&
        sd_bus_call_method(bus->system, LOGIN_NAME, LOGIN_PATH, LOGIN_NAME ".Manager",
                           "GetSession", NULL, &reply, "s", session) >= 0 &&
        sd_bus_message_read(reply, "o", &path) >= 0) {
        bus->session_path = strdup(path);
        sd_bus_match_signal(bus->system, NULL, LOGIN_NAME, path, LOGIN_NAME ".Session",
                            "Lock", on_lock_signal, bus);
    }
    sd_bus_message_unref(reply);
    free(id);
}

static int on_call_reply(sd_bus_message *m, struct spiral_bus *bus, const char *title) {
    const sd_bus_error *error = sd_bus_message_get_error(m);
    if (!error) return 0;
    const char *why = error->message ? error->message : error->name;
    wlr_log(WLR_ERROR, "%s: %s", title, why);
    if (!bus->server->locked) spiral_toast_message(bus->server, title, why, true);
    return 0;
}

static int on_brightness_reply(sd_bus_message *m, void *data, sd_bus_error *ret) {
    return on_call_reply(m, data, "Brightness failed");
}

static int on_power_reply(sd_bus_message *m, void *data, sd_bus_error *ret) {
    return on_call_reply(m, data, "Power action failed");
}

bool spiral_bus_set_brightness(struct spiral_server *server, const char *name, uint32_t value) {
    struct spiral_bus *bus = server->bus;
    if (!bus || !bus->system) return false;
    const char *path = bus->session_path ? bus->session_path : LOGIN_PATH "/session/auto";
    return sd_bus_call_method_async(bus->system, NULL, LOGIN_NAME, path, LOGIN_NAME ".Session",
                                    "SetBrightness", on_brightness_reply, bus,
                                    "ssu", "backlight", name, value) >= 0;
}

/* method is Suspend, Reboot or PowerOff; interactive lets polkit ask. */
bool spiral_bus_power(struct spiral_server *server, const char *method) {
    struct spiral_bus *bus = server->bus;
    if (!bus || !bus->system) return false;
    return sd_bus_call_method_async(bus->system, NULL, LOGIN_NAME, LOGIN_PATH,
                                    LOGIN_NAME ".Manager", method, on_power_reply, bus,
                                    "b", 1) >= 0;
}

static struct wl_event_source *watch(struct spiral_server *server, sd_bus *bus) {
    return wl_event_loop_add_fd(server->event_loop, sd_bus_get_fd(bus), WL_EVENT_READABLE,
                                handle_readable, server);
}

void spiral_bus_init(struct spiral_server *server) {
    struct spiral_bus *bus = calloc(1, sizeof(*bus));
    if (!bus) return;
    bus->server = server;
    bus->inhibit_fd = -1;
    server->bus = bus;

    if (sd_bus_open_user(&bus->user) >= 0) {
        if (sd_bus_add_object_vtable(bus->user, NULL, NOTIFY_PATH, NOTIFY_NAME,
                                     notify_vtable, bus) >= 0 &&
            sd_bus_match_signal(bus->user, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                "org.freedesktop.DBus", "NameOwnerChanged",
                                on_name_owner_changed, bus) >= 0 &&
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

    /* Only a real session (not nested or headless) owns suspend and locking. */
    if (server->session && sd_bus_open_system(&bus->system) >= 0) {
        bus->sleep_timer = wl_event_loop_add_timer(server->event_loop, handle_sleep_timer, bus);
        sd_bus_match_signal(bus->system, NULL, LOGIN_NAME, LOGIN_PATH, LOGIN_NAME ".Manager",
                            "PrepareForSleep", on_prepare_sleep, bus);
        take_inhibitor(bus);
        watch_session_lock(bus);
        bus->system_source = watch(server, bus->system);
    }
    spiral_bus_dispatch(server);
}

void spiral_bus_finish(struct spiral_server *server) {
    struct spiral_bus *bus = server->bus;
    if (!bus) return;
    release_inhibitor(bus);
    if (bus->sleep_timer) wl_event_source_remove(bus->sleep_timer);
    if (bus->user_source) wl_event_source_remove(bus->user_source);
    if (bus->system_source) wl_event_source_remove(bus->system_source);
    sd_bus_flush_close_unref(bus->user);
    sd_bus_flush_close_unref(bus->system);
    free(bus->session_path);
    free(bus);
    server->bus = NULL;
}
