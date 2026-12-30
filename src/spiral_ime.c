/* Input method relay (text-input-v3, input-method-v2) for one seat, plus the
 * virtual keyboard an input method uses to hand keys back to applications. */
#define _GNU_SOURCE
#include "spiral_internal.h"

#include <stdlib.h>
#include <time.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/util/log.h>

struct ime_text_input {
    struct wl_list link;
    struct spiral_ime *ime;
    struct wlr_text_input_v3 *wlr;
    struct wl_listener enable, commit, disable, destroy;
};

struct ime_popup {
    struct wl_list link;
    struct spiral_ime *ime;
    struct wlr_input_popup_surface_v2 *wlr;
    struct wlr_scene_tree *tree;
    struct wl_listener commit, destroy;
};

struct ime_vkbd {
    struct wl_list link;
    struct spiral_ime *ime;
    struct wlr_virtual_keyboard_v1 *wlr;
    uint8_t held[SPIRAL_KEY_BYTES]; /* presses forwarded to a client */
    struct wl_listener key, modifiers, destroy;
};

struct spiral_ime {
    struct spiral_server *server;
    struct wlr_text_input_manager_v3 *text_manager;
    struct wlr_input_method_manager_v2 *im_manager;
    struct wlr_virtual_keyboard_manager_v1 *vkbd_manager;
    struct wl_list text_inputs, popups, vkbds;

    struct wlr_input_method_v2 *im; /* one per seat */
    struct wlr_input_method_keyboard_grab_v2 *grab;
    struct wlr_text_input_v3 *active; /* the text input the method works for */

    struct wl_listener new_text_input, new_im, new_vkbd, focus_change;
    struct wl_listener im_commit, im_popup, im_grab, im_destroy, grab_destroy;
};

static uint32_t now_msec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* Popups (candidate windows) */

struct surface_pos {
    struct wlr_surface *surface;
    int x, y;
    bool found;
};

static void find_surface(struct wlr_scene_buffer *buffer, int sx, int sy, void *data) {
    struct surface_pos *pos = data;
    struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(buffer);
    if (ss && ss->surface == pos->surface) {
        pos->x = sx;
        pos->y = sy;
        pos->found = true;
    }
}

static void place_popup(struct ime_popup *popup) {
    struct spiral_server *server = popup->ime->server;
    struct wlr_text_input_v3 *ti = popup->ime->active;
    struct wlr_surface *surface = popup->wlr->surface;
    struct surface_pos pos = { .surface = ti ? ti->focused_surface : NULL };
    if (ti && !server->locked && wlr_surface_has_buffer(surface))
        wlr_scene_node_for_each_buffer(&server->scene->tree.node, find_surface, &pos);
    wlr_scene_node_set_enabled(&popup->tree->node, pos.found);
    if (!pos.found) return;

    struct wlr_box cursor = {0, 0, pos.surface->current.width, pos.surface->current.height};
    if (ti->active_features & WLR_TEXT_INPUT_V3_FEATURE_CURSOR_RECTANGLE)
        cursor = ti->current.cursor_rectangle;
    cursor.x += pos.x;
    cursor.y += pos.y;

    struct wlr_output *output =
        wlr_output_layout_output_at(server->output_layout, cursor.x, cursor.y);
    if (!output) {
        struct spiral_output *primary = spiral_primary_output(server);
        if (primary) output = primary->wlr_output;
    }
    struct wlr_box bounds;
    wlr_output_layout_get_box(server->output_layout, output, &bounds);

    int x, y;
    spiral_popup_place(bounds.x, bounds.y, bounds.width, bounds.height,
                       cursor.x, cursor.y, cursor.height,
                       surface->current.width, surface->current.height, &x, &y);
    wlr_scene_node_set_position(&popup->tree->node, x, y);
    struct wlr_box rect = {cursor.x - x, cursor.y - y, cursor.width, cursor.height};
    wlr_input_popup_surface_v2_send_text_input_rectangle(popup->wlr, &rect);
}

static void handle_popup_commit(struct wl_listener *listener, void *data) {
    struct ime_popup *popup = wl_container_of(listener, popup, commit);
    place_popup(popup);
}

static void handle_popup_destroy(struct wl_listener *listener, void *data) {
    struct ime_popup *popup = wl_container_of(listener, popup, destroy);
    wl_list_remove(&popup->commit.link);
    wl_list_remove(&popup->destroy.link);
    wl_list_remove(&popup->link);
    wlr_scene_node_destroy(&popup->tree->node);
    free(popup);
}

static void handle_im_popup(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, im_popup);
    struct wlr_input_popup_surface_v2 *wlr = data;
    struct ime_popup *popup = calloc(1, sizeof(*popup));
    if (!popup) return;
    popup->ime = ime;
    popup->wlr = wlr;
    popup->tree = wlr_scene_tree_create(ime->server->ime_tree);
    if (!popup->tree || !wlr_scene_subsurface_tree_create(popup->tree, wlr->surface)) {
        if (popup->tree) wlr_scene_node_destroy(&popup->tree->node);
        free(popup);
        return;
    }
    popup->commit.notify = handle_popup_commit;
    wl_signal_add(&wlr->surface->events.commit, &popup->commit);
    popup->destroy.notify = handle_popup_destroy;
    wl_signal_add(&wlr->events.destroy, &popup->destroy);
    wl_list_insert(&ime->popups, &popup->link);
    place_popup(popup);
}

/* Relay */

static void send_state(struct wlr_input_method_v2 *im, struct wlr_text_input_v3 *ti) {
    if (ti->active_features & WLR_TEXT_INPUT_V3_FEATURE_SURROUNDING_TEXT) {
        const char *text = ti->current.surrounding.text;
        wlr_input_method_v2_send_surrounding_text(im, text ? text : "",
            ti->current.surrounding.cursor, ti->current.surrounding.anchor);
    }
    wlr_input_method_v2_send_text_change_cause(im, ti->current.text_change_cause);
    if (ti->active_features & WLR_TEXT_INPUT_V3_FEATURE_CONTENT_TYPE) {
        wlr_input_method_v2_send_content_type(im, ti->current.content_type.hint,
                                              ti->current.content_type.purpose);
    }
    wlr_input_method_v2_send_done(im);
}

/* Pick the focused, enabled text input and tell the input method what changed. */
static void update(struct spiral_ime *ime, bool changed) {
    struct wlr_text_input_v3 *target = NULL;
    struct ime_text_input *ti;
    if (ime->im && !ime->server->locked) {
        wl_list_for_each(ti, &ime->text_inputs, link) {
            if (ti->wlr->focused_surface && ti->wlr->current_enabled) {
                target = ti->wlr;
                break;
            }
        }
    }
    if (target != ime->active) {
        if (ime->active && ime->im) {
            wlr_input_method_v2_send_deactivate(ime->im);
            wlr_input_method_v2_send_done(ime->im);
        }
        ime->active = target;
        if (target) {
            wlr_input_method_v2_send_activate(ime->im);
            send_state(ime->im, target);
        }
    } else if (target && changed) {
        send_state(ime->im, target);
    }
    struct ime_popup *popup;
    wl_list_for_each(popup, &ime->popups, link) place_popup(popup);
}

static void enter_leave(struct spiral_ime *ime, struct wlr_text_input_v3 *ti,
                        struct wlr_surface *surface) {
    if (ti->focused_surface && ti->focused_surface != surface) {
        wlr_text_input_v3_send_leave(ti);
        /* The client has to enable again after the next enter. */
        ti->pending_enabled = ti->current_enabled = false;
    }
    if (surface && !ti->focused_surface &&
        wl_resource_get_client(ti->resource) == wl_resource_get_client(surface->resource))
        wlr_text_input_v3_send_enter(ti, surface);
}

/* Every grant and loss of keyboard focus ends up here, including lock. */
static void handle_focus_change(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, focus_change);
    struct wlr_seat_keyboard_focus_change_event *ev = data;
    struct ime_text_input *ti;
    wl_list_for_each(ti, &ime->text_inputs, link) enter_leave(ime, ti->wlr, ev->new_surface);
    update(ime, false);
}

static void handle_text_enable(struct wl_listener *listener, void *data) {
    struct ime_text_input *ti = wl_container_of(listener, ti, enable);
    update(ti->ime, ti->ime->active == ti->wlr);
}

static void handle_text_commit(struct wl_listener *listener, void *data) {
    struct ime_text_input *ti = wl_container_of(listener, ti, commit);
    update(ti->ime, ti->ime->active == ti->wlr);
}

static void handle_text_disable(struct wl_listener *listener, void *data) {
    struct ime_text_input *ti = wl_container_of(listener, ti, disable);
    update(ti->ime, false);
}

static void handle_text_destroy(struct wl_listener *listener, void *data) {
    struct ime_text_input *ti = wl_container_of(listener, ti, destroy);
    struct spiral_ime *ime = ti->ime;
    wl_list_remove(&ti->enable.link);
    wl_list_remove(&ti->commit.link);
    wl_list_remove(&ti->disable.link);
    wl_list_remove(&ti->destroy.link);
    wl_list_remove(&ti->link);
    free(ti);
    update(ime, false);
}

static void handle_new_text_input(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, new_text_input);
    struct wlr_text_input_v3 *wlr = data;
    if (wlr->seat != ime->server->seat) return;
    struct ime_text_input *ti = calloc(1, sizeof(*ti));
    if (!ti) return;
    ti->ime = ime;
    ti->wlr = wlr;
    ti->enable.notify = handle_text_enable;
    wl_signal_add(&wlr->events.enable, &ti->enable);
    ti->commit.notify = handle_text_commit;
    wl_signal_add(&wlr->events.commit, &ti->commit);
    ti->disable.notify = handle_text_disable;
    wl_signal_add(&wlr->events.disable, &ti->disable);
    ti->destroy.notify = handle_text_destroy;
    wl_signal_add(&wlr->events.destroy, &ti->destroy);
    wl_list_insert(ime->text_inputs.prev, &ti->link);
    enter_leave(ime, wlr, ime->server->seat->keyboard_state.focused_surface);
}

static void handle_im_commit(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, im_commit);
    struct wlr_text_input_v3 *ti = ime->active;
    const struct wlr_input_method_v2_state *state = &ime->im->current;
    if (!ti) return;
    if (state->preedit.text) {
        wlr_text_input_v3_send_preedit_string(ti, state->preedit.text,
            state->preedit.cursor_begin, state->preedit.cursor_end);
    }
    if (state->commit_text) wlr_text_input_v3_send_commit_string(ti, state->commit_text);
    if (state->delete.before_length || state->delete.after_length) {
        wlr_text_input_v3_send_delete_surrounding_text(ti,
            state->delete.before_length, state->delete.after_length);
    }
    wlr_text_input_v3_send_done(ti);
}

/* Virtual keyboard */

static void release_held(struct ime_vkbd *vk) {
    struct wlr_seat *seat = vk->ime->server->seat;
    for (uint32_t key = 0; key < SPIRAL_KEY_BYTES * 8; key++) {
        if (!(vk->held[key / 8] & (1 << (key % 8)))) continue;
        vk->held[key / 8] &= ~(1 << (key % 8));
        wlr_seat_keyboard_notify_key(seat, now_msec(), key, WL_KEYBOARD_KEY_STATE_RELEASED);
    }
}

/* Only the input method may type, and never while locked. Other clients'
 * virtual keyboards are accepted by the protocol but their keys are dropped. */
static bool vkbd_allowed(const struct ime_vkbd *vk) {
    const struct spiral_ime *ime = vk->ime;
    return !ime->server->locked && ime->im &&
           wl_resource_get_client(vk->wlr->resource) == wl_resource_get_client(ime->im->resource);
}

/* Forwarded keys skip Spiral shortcuts, its editors and the grab. */
static void handle_vkbd_key(struct wl_listener *listener, void *data) {
    struct ime_vkbd *vk = wl_container_of(listener, vk, key);
    struct wlr_seat *seat = vk->ime->server->seat;
    struct wlr_keyboard_key_event *ev = data;
    if (ev->keycode >= SPIRAL_KEY_BYTES * 8) return;
    uint8_t *byte = &vk->held[ev->keycode / 8], bit = 1 << (ev->keycode % 8);
    if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        if (!vkbd_allowed(vk)) return;
        *byte |= bit;
        wlr_seat_set_keyboard(seat, &vk->wlr->keyboard);
    } else {
        if (!(*byte & bit)) return;
        *byte &= ~bit;
    }
    wlr_seat_keyboard_notify_key(seat, ev->time_msec, ev->keycode, ev->state);
}

static void handle_vkbd_modifiers(struct wl_listener *listener, void *data) {
    struct ime_vkbd *vk = wl_container_of(listener, vk, modifiers);
    if (!vkbd_allowed(vk)) return;
    wlr_seat_set_keyboard(vk->ime->server->seat, &vk->wlr->keyboard);
    wlr_seat_keyboard_notify_modifiers(vk->ime->server->seat, &vk->wlr->keyboard.modifiers);
}

static void handle_vkbd_destroy(struct wl_listener *listener, void *data) {
    struct ime_vkbd *vk = wl_container_of(listener, vk, destroy);
    struct spiral_server *server = vk->ime->server;
    release_held(vk);
    wl_list_remove(&vk->key.link);
    wl_list_remove(&vk->modifiers.link);
    wl_list_remove(&vk->destroy.link);
    wl_list_remove(&vk->link);
    if (server->seat->keyboard_state.keyboard == &vk->wlr->keyboard &&
        !wl_list_empty(&server->keyboards)) {
        struct spiral_keyboard *kb = wl_container_of(server->keyboards.next, kb, link);
        wlr_seat_set_keyboard(server->seat, kb->wlr_keyboard);
    }
    free(vk);
}

static void handle_new_vkbd(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, new_vkbd);
    struct wlr_virtual_keyboard_v1 *wlr = data;
    struct wlr_seat *seat = ime->server->seat;
    if (wlr->seat != seat) return;
    struct ime_vkbd *vk = calloc(1, sizeof(*vk));
    if (!vk) return;
    vk->ime = ime;
    vk->wlr = wlr;
    vk->key.notify = handle_vkbd_key;
    wl_signal_add(&wlr->keyboard.events.key, &vk->key);
    vk->modifiers.notify = handle_vkbd_modifiers;
    wl_signal_add(&wlr->keyboard.events.modifiers, &vk->modifiers);
    vk->destroy.notify = handle_vkbd_destroy;
    wl_signal_add(&wlr->keyboard.base.events.destroy, &vk->destroy);
    wl_list_insert(&ime->vkbds, &vk->link);
    /* Clients need wl_keyboard to receive these keys, even with no real keyboard. */
    wlr_seat_set_capabilities(seat, seat->capabilities | WL_SEAT_CAPABILITY_KEYBOARD);
}

/* Input method */

static void handle_grab_destroy(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, grab_destroy);
    struct wlr_input_method_keyboard_grab_v2 *grab = ime->grab;
    wl_list_remove(&ime->grab_destroy.link);
    ime->grab = NULL;
    /* Keys the method forwarded and never released would repeat forever. */
    struct ime_vkbd *vk;
    wl_list_for_each(vk, &ime->vkbds, link) release_held(vk);
    if (grab->keyboard) {
        wlr_seat_set_keyboard(ime->server->seat, grab->keyboard);
        wlr_seat_keyboard_notify_modifiers(ime->server->seat, &grab->keyboard->modifiers);
    }
}

static void handle_im_grab(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, im_grab);
    ime->grab = data;
    ime->grab_destroy.notify = handle_grab_destroy;
    wl_signal_add(&ime->grab->events.destroy, &ime->grab_destroy);
    /* Setting a keyboard reports the held modifiers, which are private while locked. */
    if (!ime->server->locked && !wl_list_empty(&ime->server->keyboards)) {
        struct spiral_keyboard *kb =
            wl_container_of(ime->server->keyboards.next, kb, link);
        wlr_input_method_keyboard_grab_v2_set_keyboard(ime->grab, kb->wlr_keyboard);
    }
}

static void handle_im_destroy(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, im_destroy);
    wl_list_remove(&ime->im_commit.link);
    wl_list_remove(&ime->im_popup.link);
    wl_list_remove(&ime->im_grab.link);
    wl_list_remove(&ime->im_destroy.link);
    ime->im = NULL;
    /* An empty done clears any half-composed text left in the client. */
    if (ime->active) wlr_text_input_v3_send_done(ime->active);
    ime->active = NULL;
    update(ime, false);
}

static void handle_new_im(struct wl_listener *listener, void *data) {
    struct spiral_ime *ime = wl_container_of(listener, ime, new_im);
    struct wlr_input_method_v2 *im = data;
    if (im->seat != ime->server->seat || ime->im) {
        wlr_input_method_v2_send_unavailable(im);
        return;
    }
    ime->im = im;
    ime->im_commit.notify = handle_im_commit;
    wl_signal_add(&im->events.commit, &ime->im_commit);
    ime->im_popup.notify = handle_im_popup;
    wl_signal_add(&im->events.new_popup_surface, &ime->im_popup);
    ime->im_grab.notify = handle_im_grab;
    wl_signal_add(&im->events.grab_keyboard, &ime->im_grab);
    ime->im_destroy.notify = handle_im_destroy;
    wl_signal_add(&im->events.destroy, &ime->im_destroy);
    update(ime, false);
}

/* Hooks for the seat and the lock screen */

bool spiral_ime_grabbing(const struct spiral_server *server) {
    const struct spiral_ime *ime = server->ime;
    return ime && !server->locked && ime->active && ime->grab;
}

void spiral_ime_send_key(struct spiral_server *server, struct wlr_keyboard *kb,
                         const struct wlr_keyboard_key_event *ev) {
    if (!server->ime || server->locked || !server->ime->grab) return;
    wlr_input_method_keyboard_grab_v2_set_keyboard(server->ime->grab, kb);
    wlr_input_method_keyboard_grab_v2_send_key(server->ime->grab, ev->time_msec,
                                               ev->keycode, ev->state);
}

bool spiral_ime_modifiers(struct spiral_server *server, struct wlr_keyboard *kb) {
    if (!spiral_ime_grabbing(server)) return false;
    wlr_input_method_keyboard_grab_v2_set_keyboard(server->ime->grab, kb);
    wlr_input_method_keyboard_grab_v2_send_modifiers(server->ime->grab, &kb->modifiers);
    return true;
}

/* Called as the screen locks: lift everything the method still thinks is held. */
void spiral_ime_lock(struct spiral_server *server) {
    struct spiral_ime *ime = server->ime;
    if (!ime) return;
    struct spiral_keyboard *kb;
    wl_list_for_each(kb, &server->keyboards, link) {
        for (uint32_t key = 0; ime->grab && key < SPIRAL_KEY_BYTES * 8; key++) {
            if (kb->ime_keys[key / 8] & (1 << (key % 8))) {
                wlr_input_method_keyboard_grab_v2_send_key(ime->grab, now_msec(), key,
                    WL_KEYBOARD_KEY_STATE_RELEASED);
            }
        }
        memset(kb->ime_keys, 0, sizeof(kb->ime_keys));
    }
    if (ime->grab) {
        struct wlr_keyboard_modifiers none = {0};
        wlr_input_method_keyboard_grab_v2_send_modifiers(ime->grab, &none);
    }
    struct ime_vkbd *vk;
    wl_list_for_each(vk, &ime->vkbds, link) release_held(vk);
}

void spiral_ime_init(struct spiral_server *server) {
    struct spiral_ime *ime = calloc(1, sizeof(*ime));
    if (!ime) return;
    ime->server = server;
    wl_list_init(&ime->text_inputs);
    wl_list_init(&ime->popups);
    wl_list_init(&ime->vkbds);
    ime->text_manager = wlr_text_input_manager_v3_create(server->wl_display);
    ime->im_manager = wlr_input_method_manager_v2_create(server->wl_display);
    ime->vkbd_manager = wlr_virtual_keyboard_manager_v1_create(server->wl_display);
    if (!ime->text_manager || !ime->im_manager || !ime->vkbd_manager) {
        wlr_log(WLR_ERROR, "Input method support unavailable");
        free(ime);
        return;
    }
    ime->new_text_input.notify = handle_new_text_input;
    wl_signal_add(&ime->text_manager->events.new_text_input, &ime->new_text_input);
    ime->new_im.notify = handle_new_im;
    wl_signal_add(&ime->im_manager->events.new_input_method, &ime->new_im);
    ime->new_vkbd.notify = handle_new_vkbd;
    wl_signal_add(&ime->vkbd_manager->events.new_virtual_keyboard, &ime->new_vkbd);
    ime->focus_change.notify = handle_focus_change;
    wl_signal_add(&server->seat->keyboard_state.events.focus_change, &ime->focus_change);
    server->ime = ime;
}

/* Clients are gone by now, so only the global listeners remain. */
void spiral_ime_finish(struct spiral_server *server) {
    struct spiral_ime *ime = server->ime;
    if (!ime) return;
    wl_list_remove(&ime->new_text_input.link);
    wl_list_remove(&ime->new_im.link);
    wl_list_remove(&ime->new_vkbd.link);
    wl_list_remove(&ime->focus_change.link);
    free(ime);
    server->ime = NULL;
}
