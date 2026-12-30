#define _GNU_SOURCE
#include "spiral_internal.h"
#include "spiral_capture.h"
#include "spiral_render.h"

#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

static void wipe_password(struct spiral_server *server) {
    explicit_bzero(server->lock_password, sizeof(server->lock_password));
    server->lock_len = 0;
}

static void request_frames(struct spiral_server *server) {
    struct spiral_output *out;
    server->lock_dirty = true;
    wl_list_for_each(out, &server->outputs, link) wlr_output_schedule_frame(out->wlr_output);
}

/* The opaque rectangle covers every output, including ones plugged in later. */
void spiral_lock_geometry(struct spiral_server *server) {
    struct wlr_box box;
    wlr_output_layout_get_box(server->output_layout, NULL, &box);
    if (server->lock_rect && !wlr_box_empty(&box)) {
        wlr_scene_node_set_position(&server->lock_rect->node, box.x, box.y);
        wlr_scene_rect_set_size(server->lock_rect, box.width, box.height);
    }
    if (server->locked) request_frames(server);
}

void spiral_lock(struct spiral_server *server) {
    if (server->locked) return;
    server->locked = true;
    server->awake_since = time(NULL);
    spiral_mediakeys_stop(server);
    spiral_switcher_cancel(server);
    server->lock_failed = false;
    wipe_password(server);
    server->launch_session = 0;
    server->pending_g = false;
    if (server->prompt_active) {
        server->prompt_active = false;
        server->prompt_buf[0] = '\0';
        server->prompt_len = 0;
    }
    server->actions_prompt_id = 0;
    spiral_sub_close(server);
    spiral_toast_hide(server);
    spiral_capture_drop_windows(server);
    spiral_ime_lock(server);
    wlr_seat_pointer_end_grab(server->seat);
    wlr_seat_keyboard_end_grab(server->seat);
    wlr_seat_keyboard_clear_focus(server->seat);
    spiral_pointer_update(server); /* release any pointer lock or confinement */
    wlr_seat_pointer_clear_focus(server->seat);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    wlr_scene_node_set_enabled(&server->lock_tree->node, true);
    spiral_lock_geometry(server);
    wlr_log(WLR_INFO, "Screen locked");
}

static void unlock(struct spiral_server *server) {
    server->locked = false;
    wipe_password(server);
    wlr_scene_node_set_enabled(&server->lock_tree->node, false);
    server->last_input_ts = time(NULL);
    spiral_restore_keyboard_focus(server);
    spiral_redraw(server);
    wlr_log(WLR_INFO, "Screen unlocked");
}

static void end_auth(struct spiral_server *server) {
    if (server->auth_source) wl_event_source_remove(server->auth_source);
    server->auth_source = NULL;
    if (server->auth_fd >= 0) close(server->auth_fd);
    server->auth_fd = -1;
}

static int handle_auth_result(int fd, uint32_t mask, void *data) {
    struct spiral_server *server = data;
    char result = 0;
    bool ok = read(fd, &result, 1) == 1 && result == '1';
    end_auth(server);
    if (ok) {
        unlock(server);
    } else {
        server->lock_failed = true;
        request_frames(server);
    }
    return 0;
}

static void start_auth(struct spiral_server *server) {
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC)) return;
    if (pipe2(out, O_CLOEXEC)) {
        close(in[0]);
        close(in[1]);
        return;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
    char *argv[] = { "spiral", "--auth-helper", NULL };
    pid_t pid;
    int rc = posix_spawn(&pid, "/proc/self/exe", &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(in[0]);
    close(out[1]);
    if (rc == 0 && write(in[1], server->lock_password, server->lock_len) == (ssize_t)server->lock_len) {
        server->auth_fd = out[0];
        server->auth_source = wl_event_loop_add_fd(server->event_loop, out[0], WL_EVENT_READABLE,
                                                   handle_auth_result, server);
    }
    close(in[1]);
    wipe_password(server);
    if (!server->auth_source) {
        wlr_log(WLR_ERROR, "Could not start the password check");
        if (server->auth_fd >= 0) end_auth(server);
        else close(out[0]);
        server->lock_failed = true;
    }
}

void spiral_lock_key(struct spiral_server *server, uint32_t mods, uint32_t sym) {
    if (server->auth_fd >= 0) return; /* a check is in flight */
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        if (server->lock_len) start_auth(server);
    } else if (sym == XKB_KEY_Escape ||
               ((mods & WLR_MODIFIER_CTRL) && (sym == XKB_KEY_u || sym == XKB_KEY_U))) {
        wipe_password(server);
    } else if (sym == XKB_KEY_BackSpace) {
        if (!server->lock_len) return;
        do {
            server->lock_len--;
        } while (server->lock_len && (server->lock_password[server->lock_len] & 0xc0) == 0x80);
        explicit_bzero(server->lock_password + server->lock_len,
                       sizeof(server->lock_password) - server->lock_len);
    } else if (!(mods & (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO))) {
        char bytes[8];
        int len = xkb_keysym_to_utf8(sym, bytes, sizeof(bytes)) - 1;
        if (len <= 0 || (unsigned char)bytes[0] < 32 || bytes[0] == 127 ||
            server->lock_len + len >= sizeof(server->lock_password)) return;
        memcpy(server->lock_password + server->lock_len, bytes, len);
        server->lock_len += len;
        server->lock_failed = false;
        explicit_bzero(bytes, sizeof(bytes));
    } else {
        return;
    }
    request_frames(server);
}

void spiral_lock_render(struct spiral_server *server) {
    struct spiral_output *out = spiral_primary_output(server);
    if (!server->locked || !server->lock_dirty || !out) return;
    server->lock_dirty = false;

    /* One masked dot per character; the password itself is never drawn. */
    char dots[64 * 3 + 1];
    size_t n = 0;
    for (size_t i = 0; i < server->lock_len && n + 3 < sizeof(dots); i++) {
        if ((server->lock_password[i] & 0xc0) == 0x80) continue;
        memcpy(dots + n, "\xe2\x80\xa2", 3);
        n += 3;
    }
    dots[n] = '\0';

    struct spiral_screen_spec screen;
    memset(&screen, 0, sizeof(screen));
    screen.tile_count = 1;
    screen.has_center_input = true;
    screen.center_input.icon = DS_ICON_LOCK;
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(screen.center_input.heading, sizeof(screen.center_input.heading), "%H:%M", &tm_now);
    screen.center_input.text = dots;
    screen.center_input.placeholder = "Password";
    snprintf(screen.center_input.hint, sizeof(screen.center_input.hint), "%s",
             server->auth_fd >= 0 ? "Checking…" :
             server->lock_failed ? "Wrong password · try again" : "Enter to unlock");

    struct spiral_layout layout;
    spiral_layout_ui(&layout, 1, out->width, out->height, 320,
                     server->cfg.cell_shrink, server->cfg.cell_gap);
    struct wlr_buffer *buf = spiral_render_screen_buffer(out->width, out->height,
                                                         &server->cfg, &layout, &screen);
    spiral_set_scene_buffer(server, &server->lock_buffer_node, server->lock_tree, buf,
                            0, 0, out->width, out->height);
}

void spiral_lock_finish(struct spiral_server *server) {
    end_auth(server);
    wipe_password(server);
}
