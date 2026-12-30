#define _GNU_SOURCE
#include "spiral_internal.h"
#include "spiral_osd.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/util/log.h>

#define OSD_MS 1500
#define REPEAT_MIN_MS 80
#define REPEAT_MAX_TICKS 200 /* in case a release is ever lost */

struct spiral_mediakeys {
    struct wl_event_source *repeat_timer;
    const struct spiral_keyboard *kb; /* NULL when nothing is held */
    uint32_t keycode;
    enum spiral_media_key key;
    int ticks;

    /* The wpctl call in flight; its output is the new volume. */
    int fd; /* -1 when idle */
    struct wl_event_source *source;
    enum spiral_media_key query;
    char out[128];
    size_t len;
};

/* Feedback reuses the one toast, so it replaces rather than stacks. */
static void osd(struct spiral_server *server, const char *title, const char *body, bool alert) {
    if (server->locked) return;
    spiral_toast_message(server, title, body, alert);
    if (server->toast_timer) wl_event_source_timer_update(server->toast_timer, OSD_MS);
}

static bool spawn(char **argv, int stdout_fd) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    if (posix_spawn_file_actions_init(&actions)) return false;
    if (posix_spawnattr_init(&attr)) {
        posix_spawn_file_actions_destroy(&actions);
        return false;
    }
    if (stdout_fd >= 0) posix_spawn_file_actions_adddup2(&actions, stdout_fd, STDOUT_FILENO);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    pid_t pid; /* reaped by the compositor's child timer */
    bool ok = posix_spawnp(&pid, argv[0], &actions, &attr, argv, environ) == 0;
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    return ok;
}

static void end_query(struct spiral_mediakeys *mk) {
    if (mk->source) wl_event_source_remove(mk->source);
    mk->source = NULL;
    if (mk->fd >= 0) close(mk->fd);
    mk->fd = -1;
}

static int handle_query(int fd, uint32_t mask, void *data) {
    struct spiral_server *server = data;
    struct spiral_mediakeys *mk = server->mediakeys;
    ssize_t n = read(fd, mk->out + mk->len, sizeof(mk->out) - 1 - mk->len);
    if (n > 0) {
        mk->len += n;
        if (mk->len < sizeof(mk->out) - 1) return 0;
    } else if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
        return 0;
    }
    mk->out[mk->len] = '\0';
    bool mic = mk->query == MKEY_MIC_MUTE;
    end_query(mk);

    int pct = 0;
    bool muted = false;
    char title[64];
    if (!spiral_parse_volume(mk->out, &pct, &muted)) {
        osd(server, mic ? "Microphone unavailable" : "Volume unavailable", "wpctl failed", true);
        return 0;
    }
    if (mic) {
        osd(server, muted ? "Mic muted" : "Mic on", "", false);
    } else {
        snprintf(title, sizeof(title), muted ? "Muted" : "Volume %d%%", pct);
        osd(server, title, "", false);
    }
    return 0;
}

static void query_volume(struct spiral_server *server, enum spiral_media_key key) {
    struct spiral_mediakeys *mk = server->mediakeys;
    const char *cmd =
        key == MKEY_VOL_UP   ? SPIRAL_CMD_VOL_UP " && " SPIRAL_CMD_GET_SINK :
        key == MKEY_VOL_DOWN ? SPIRAL_CMD_VOL_DOWN " && " SPIRAL_CMD_GET_SINK :
        key == MKEY_MUTE     ? SPIRAL_CMD_MUTE " && " SPIRAL_CMD_GET_SINK :
                               SPIRAL_CMD_MIC_MUTE " && " SPIRAL_CMD_GET_MIC;
    int fds[2];
    end_query(mk); /* only the newest answer matters */
    if (pipe2(fds, O_CLOEXEC)) return;
    char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
    bool ok = spawn(argv, fds[1]);
    close(fds[1]);
    if (ok && fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0) {
        mk->fd = fds[0];
        mk->query = key;
        mk->len = 0;
        mk->source = wl_event_loop_add_fd(server->event_loop, mk->fd, WL_EVENT_READABLE,
                                          handle_query, server);
        if (!mk->source) end_query(mk);
    } else {
        close(fds[0]);
        osd(server, "Volume unavailable", "Could not run wpctl", true);
    }
}

static void player(struct spiral_server *server, const char *cmd, const char *label) {
    char buf[64];
    char *argv[8] = {0};
    snprintf(buf, sizeof(buf), "%s", cmd);
    if (spiral_parse_argv(buf, argv, 8) && spawn(argv, -1)) osd(server, label, "", false);
    else osd(server, "Media key failed", "Could not run playerctl", true);
}

static void brightness(struct spiral_server *server, int dir) {
    char name[128], title[64];
    long cur = 0, max = 0;
    if (!spiral_backlight_read("/sys/class/backlight", name, sizeof(name), &cur, &max)) {
        osd(server, "No backlight", "", true);
        return;
    }
    long next = spiral_brightness_step(cur, max, dir);
    if (!spiral_bus_set_brightness(server, name, (uint32_t)next)) {
        osd(server, "Brightness unavailable", "No logind session", true);
        return;
    }
    snprintf(title, sizeof(title), "Brightness %ld%%", (next * 100 + max / 2) / max);
    osd(server, title, "", false);
}

static void run(struct spiral_server *server, enum spiral_media_key key) {
    switch (key) {
    case MKEY_VOL_UP:
    case MKEY_VOL_DOWN:
    case MKEY_MUTE:
    case MKEY_MIC_MUTE:    query_volume(server, key); break;
    case MKEY_PLAY:        player(server, SPIRAL_CMD_PLAY, "Play / Pause"); break;
    case MKEY_PAUSE:       player(server, SPIRAL_CMD_PAUSE, "Pause"); break;
    case MKEY_NEXT:        player(server, SPIRAL_CMD_NEXT, "Next track"); break;
    case MKEY_PREV:        player(server, SPIRAL_CMD_PREV, "Previous track"); break;
    case MKEY_STOP:        player(server, SPIRAL_CMD_STOP, "Stop"); break;
    case MKEY_BRIGHT_UP:   brightness(server, +1); break;
    case MKEY_BRIGHT_DOWN: brightness(server, -1); break;
    case MKEY_NONE:        break;
    }
}

void spiral_mediakeys_stop(struct spiral_server *server) {
    struct spiral_mediakeys *mk = server->mediakeys;
    if (!mk) return;
    mk->kb = NULL;
    if (mk->repeat_timer) wl_event_source_timer_update(mk->repeat_timer, 0);
}

void spiral_mediakeys_keyboard_destroyed(struct spiral_server *server,
                                         const struct spiral_keyboard *kb) {
    if (server->mediakeys && server->mediakeys->kb == kb) spiral_mediakeys_stop(server);
}

static int handle_repeat(void *data) {
    struct spiral_server *server = data;
    struct spiral_mediakeys *mk = server->mediakeys;
    if (!mk->kb || ++mk->ticks > REPEAT_MAX_TICKS ||
        (server->locked && !spiral_media_key_allowed_locked(mk->key))) {
        spiral_mediakeys_stop(server);
        return 0;
    }
    int rate = server->cfg.input.repeat_rate;
    if (rate <= 0) return 0;
    if (mk->fd < 0) run(server, mk->key); /* never pile up wpctl calls */
    int ms = 1000 / rate;
    wl_event_source_timer_update(mk->repeat_timer, ms < REPEAT_MIN_MS ? REPEAT_MIN_MS : ms);
    return 0;
}

bool spiral_mediakeys_key(struct spiral_server *server, const struct spiral_keyboard *kb,
                          uint32_t keycode, bool pressed,
                          const uint32_t *syms, int nsyms) {
    enum spiral_media_key key = MKEY_NONE;
    for (int i = 0; i < nsyms && key == MKEY_NONE; i++) key = spiral_media_key_for_sym(syms[i]);
    struct spiral_mediakeys *mk = server->mediakeys;
    if (key == MKEY_NONE) {
        if (pressed) spiral_mediakeys_stop(server);
        return false;
    }
    if (!pressed) {
        if (mk && mk->kb == kb && mk->keycode == keycode) spiral_mediakeys_stop(server);
        return true;
    }
    spiral_mediakeys_stop(server);
    if (server->locked && !spiral_media_key_allowed_locked(key)) return true;
    if (!mk) {
        mk = calloc(1, sizeof(*mk));
        if (!mk) return true;
        mk->fd = -1;
        mk->repeat_timer = wl_event_loop_add_timer(server->event_loop, handle_repeat, server);
        server->mediakeys = mk;
    }
    run(server, key);
    if (spiral_media_key_repeats(key) && mk->repeat_timer && server->cfg.input.repeat_rate > 0) {
        mk->kb = kb;
        mk->keycode = keycode;
        mk->key = key;
        mk->ticks = 0;
        wl_event_source_timer_update(mk->repeat_timer, server->cfg.input.repeat_delay);
    }
    return true;
}

void spiral_mediakeys_finish(struct spiral_server *server) {
    struct spiral_mediakeys *mk = server->mediakeys;
    if (!mk) return;
    end_query(mk);
    if (mk->repeat_timer) wl_event_source_remove(mk->repeat_timer);
    free(mk);
    server->mediakeys = NULL;
}
