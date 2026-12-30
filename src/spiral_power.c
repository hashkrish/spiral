/* Turning displays off and on: idle timeout, input wake, output power protocol.
 * Outputs stay in the output layout, so windows do not move. */
#include <wlr/backend/session.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include "spiral_internal.h"

#include <wlr/util/log.h>

#define BUTTON_BIT 0x80000000u

static bool set_output(struct spiral_server *server, struct spiral_output *out, bool on) {
    struct wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, on);
    bool ok;
    if (on) {
        /* Commit a fresh frame with the modeset so the screen is not left black. */
        spiral_render_buffers_if_dirty(server);
        ok = wlr_scene_output_build_state(out->scene_output, &state, NULL) &&
             wlr_output_commit_state(out->wlr_output, &state);
        if (!ok) {
            wlr_output_state_finish(&state);
            wlr_output_state_init(&state);
            wlr_output_state_set_enabled(&state, true);
            struct wlr_output_mode *mode = wlr_output_preferred_mode(out->wlr_output);
            if (mode) wlr_output_state_set_mode(&state, mode);
            ok = wlr_output_commit_state(out->wlr_output, &state);
        }
    } else {
        ok = wlr_output_commit_state(out->wlr_output, &state);
    }
    wlr_output_state_finish(&state);
    if (!ok) {
        wlr_log(WLR_ERROR, "Could not turn %s %s", out->wlr_output->name, on ? "on" : "off");
        return false;
    }
    out->powered_off = !on;
    if (on) wlr_output_schedule_frame(out->wlr_output);
    wlr_log(WLR_INFO, "Display %s %s", out->wlr_output->name, on ? "on" : "off");
    return true;
}

bool spiral_power_wake(struct spiral_server *server) {
    bool woke = false;
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) {
        if (out->powered_off && set_output(server, out, true)) woke = true;
    }
    return woke;
}

void spiral_power_swallow(struct spiral_server *server, uint32_t code, bool button) {
    size_t n = sizeof(server->swallowed) / sizeof(server->swallowed[0]);
    for (size_t i = 0; i < n; i++) {
        if (!server->swallowed[i]) {
            server->swallowed[i] = (code + 1) | (button ? BUTTON_BIT : 0);
            return;
        }
    }
}

/* True if this is the release of a press that only woke the screen. */
bool spiral_power_release(struct spiral_server *server, uint32_t code, bool button) {
    uint32_t want = (code + 1) | (button ? BUTTON_BIT : 0);
    size_t n = sizeof(server->swallowed) / sizeof(server->swallowed[0]);
    for (size_t i = 0; i < n; i++) {
        if (server->swallowed[i] == want) {
            server->swallowed[i] = 0;
            return true;
        }
    }
    return false;
}

void spiral_power_tick(struct spiral_server *server, time_t now) {
    if (!server->session || !server->session->active) return;
    int after = spiral_screen_off_after(server->cfg.screen_off_min, server->locked);
    if (!after) return;
    time_t since = server->last_input_ts;
    if (server->awake_since > since) since = server->awake_since;
    if (difftime(now, since) < after) return;
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) {
        if (!out->powered_off && out->wlr_output->enabled) {
            spiral_mediakeys_stop(server);
            set_output(server, out, false);
        }
    }
}

/* Hotplug, resume and VT switches light everything. */
void spiral_power_activity(struct spiral_server *server) {
    server->awake_since = time(NULL);
    spiral_power_wake(server);
}

static void handle_set_mode(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, power_set_mode);
    struct wlr_output_power_v1_set_mode_event *ev = data;
    bool on = ev->mode == ZWLR_OUTPUT_POWER_V1_MODE_ON;
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) {
        if (out->wlr_output != ev->output) continue;
        if (!on && !out->powered_off) {
            set_output(server, out, false);
        } else if (on && out->powered_off) {
            server->awake_since = time(NULL);
            set_output(server, out, true);
        }
    }
}

static void handle_session_active(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, session_active);
    spiral_mediakeys_stop(server);
    if (server->session->active) spiral_power_activity(server);
}

void spiral_power_init(struct spiral_server *server) {
    server->power_manager = wlr_output_power_manager_v1_create(server->wl_display);
    if (server->power_manager) {
        server->power_set_mode.notify = handle_set_mode;
        wl_signal_add(&server->power_manager->events.set_mode, &server->power_set_mode);
    }
    if (server->session) {
        server->session_active.notify = handle_session_active;
        wl_signal_add(&server->session->events.active, &server->session_active);
    }
}

void spiral_power_finish(struct spiral_server *server) {
    if (server->power_manager) wl_list_remove(&server->power_set_mode.link);
    if (server->session) wl_list_remove(&server->session_active.link);
    /* Outputs are torn down next; nothing should try to wake them. */
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) out->powered_off = false;
}
