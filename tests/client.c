#include "client.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

/* Events nobody checks still need a handler, or libwayland aborts. */
static void ignore(void) {}

static void attach(struct surface *s, int w, int h) {
    if (w <= 0) w = 64;
    if (h <= 0) h = 64;
    if (s->buffer && (s->buf_w != w || s->buf_h != h)) {
        wl_buffer_destroy(s->buffer);
        s->buffer = NULL;
    }
    if (!s->buffer) {
        int stride = w * 4, size = stride * h;
        int fd = memfd_create("test-buffer", MFD_CLOEXEC);
        assert(fd >= 0 && ftruncate(fd, size) == 0);
        struct wl_shm_pool *pool = wl_shm_create_pool(s->client->shm, fd, size);
        s->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
        if (s->color) {
            uint32_t *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            assert(pixels != MAP_FAILED);
            for (int i = 0; i < w * h; i++) pixels[i] = s->color;
            munmap(pixels, size);
        }
        wl_shm_pool_destroy(pool);
        close(fd);
        s->buf_w = w;
        s->buf_h = h;
    }
    wl_surface_attach(s->wl, s->buffer, 0, 0);
    wl_surface_damage_buffer(s->wl, 0, 0, w, h);
    wl_surface_commit(s->wl);
}

/* xdg-shell */

static void xdg_configure(void *data, struct xdg_surface *xdg, uint32_t serial) {
    struct surface *s = data;
    xdg_surface_ack_configure(xdg, serial);
    s->configures++;
    attach(s, s->w, s->h);
}
static const struct xdg_surface_listener xdg_listener = { .configure = xdg_configure };

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h,
                               struct wl_array *states) {
    struct surface *s = data;
    s->w = w;
    s->h = h;
    s->fullscreen = s->activated = false;
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN) s->fullscreen = true;
        if (*state == XDG_TOPLEVEL_STATE_ACTIVATED) s->activated = true;
    }
}
static void toplevel_close(void *data, struct xdg_toplevel *t) {
    ((struct surface *)data)->close_requested = true;
}
static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
    .configure_bounds = (void *)ignore,
    .wm_capabilities = (void *)ignore,
};

static void popup_configure(void *data, struct xdg_popup *p, int32_t x, int32_t y,
                            int32_t w, int32_t h) {
    struct surface *s = data;
    s->x = x;
    s->y = y;
    s->w = w;
    s->h = h;
}
static void popup_done(void *data, struct xdg_popup *p) {
    ((struct surface *)data)->popup_done = true;
}
static const struct xdg_popup_listener popup_listener = {
    .configure = popup_configure,
    .popup_done = popup_done,
    .repositioned = (void *)ignore,
};

/* layer-shell */

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
                            uint32_t w, uint32_t h) {
    struct surface *s = data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    s->configures++;
    s->w = (int)w;
    s->h = (int)h;
    attach(s, s->w, s->h);
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    ((struct surface *)data)->closed = true;
}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

/* Keyboard and pointer */

static void kb_keymap(void *data, struct wl_keyboard *kb, uint32_t format, int32_t fd,
                      uint32_t size) {
    close(fd);
}
static void kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface, struct wl_array *keys) {
    struct client *c = data;
    c->kb_focus = surface;
    c->kb_enters++;
    memset(c->down, 0, sizeof(c->down));
    uint32_t *key;
    wl_array_for_each(key, keys) {
        if (*key >= TEST_KEYS) continue;
        c->down[*key] = true;
        c->entered_of[*key]++;
    }
}
static void kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial,
                     struct wl_surface *surface) {
    struct client *c = data;
    c->kb_focus = NULL;
    c->kb_leaves++;
    memset(c->down, 0, sizeof(c->down));
}
static void kb_key(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t time,
                   uint32_t key, uint32_t state) {
    struct client *c = data;
    assert(key < TEST_KEYS);
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
        c->releases++;
        c->releases_of[key]++;
        if (!c->down[key]) c->orphan_releases++;
        c->down[key] = false;
        return;
    }
    c->keys++;
    c->last_key = key;
    c->presses_of[key]++;
    c->down[key] = true;
}
static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = kb_keymap,
    .enter = kb_enter,
    .leave = kb_leave,
    .key = kb_key,
    .modifiers = (void *)ignore,
    .repeat_info = (void *)ignore,
};

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y) {
    struct client *c = data;
    c->ptr_focus = surface;
    c->ptr_x = wl_fixed_to_double(x);
    c->ptr_y = wl_fixed_to_double(y);
    c->ptr_enters++;
}
static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *surface) {
    ((struct client *)data)->ptr_focus = NULL;
}
static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x,
                       wl_fixed_t y) {
    struct client *c = data;
    c->ptr_x = wl_fixed_to_double(x);
    c->ptr_y = wl_fixed_to_double(y);
    c->ptr_motions++;
}
static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time,
                       uint32_t button, uint32_t state) {
    struct client *c = data;
    c->buttons++;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) c->button_serial = serial;
}
static const struct wl_pointer_listener pointer_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = (void *)ignore,
    .frame = (void *)ignore,
    .axis_source = (void *)ignore,
    .axis_stop = (void *)ignore,
    .axis_discrete = (void *)ignore,
};

/* Drag and drop */

static void offer_offer(void *data, struct wl_data_offer *offer, const char *mime) {
    if (strcmp(mime, TEST_MIME) == 0) ((struct client *)data)->offer_has_mime = true;
}
static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_offer,
    .source_actions = (void *)ignore,
    .action = (void *)ignore,
};

static void dd_data_offer(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    struct client *c = data;
    c->offer_has_mime = false;
    wl_data_offer_add_listener(offer, &offer_listener, c);
}
static void drop_offer(struct client *c) {
    if (c->offer) wl_data_offer_destroy(c->offer);
    c->offer = NULL;
}
static void dd_enter(void *data, struct wl_data_device *dd, uint32_t serial,
                     struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
                     struct wl_data_offer *offer) {
    struct client *c = data;
    drop_offer(c);
    c->offer = offer;
    c->dropped = false;
    c->drag_over = surface;
    c->drag_enters++;
    if (offer) {
        wl_data_offer_accept(offer, serial, TEST_MIME);
        wl_data_offer_set_actions(offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
                                  WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    }
}
static void dd_leave(void *data, struct wl_data_device *dd) {
    struct client *c = data;
    c->drag_over = NULL;
    c->drag_leaves++;
    /* wlroots sends leave after drop too; the data is still to be read. */
    if (!c->dropped) drop_offer(c);
}
static void dd_drop(void *data, struct wl_data_device *dd) {
    struct client *c = data;
    c->drops++;
    c->dropped = true;
}
/* Clipboard offers are not under test; free them. */
static void dd_selection(void *data, struct wl_data_device *dd, struct wl_data_offer *offer) {
    if (offer) wl_data_offer_destroy(offer);
}
static const struct wl_data_device_listener data_device_listener = {
    .data_offer = dd_data_offer,
    .enter = dd_enter,
    .leave = dd_leave,
    .motion = (void *)ignore,
    .drop = dd_drop,
    .selection = dd_selection,
};

static void source_send(void *data, struct wl_data_source *s, const char *mime, int32_t fd) {
    struct client *c = data;
    c->source_sent = write(fd, "dragged", 7) == 7;
    close(fd);
}
static void source_cancelled(void *data, struct wl_data_source *s) {
    ((struct client *)data)->source_cancelled = true;
}
static void source_dropped(void *data, struct wl_data_source *s) {
    ((struct client *)data)->source_dropped = true;
}
static void source_finished(void *data, struct wl_data_source *s) {
    ((struct client *)data)->source_finished = true;
}
static const struct wl_data_source_listener source_listener = {
    .target = (void *)ignore,
    .send = source_send,
    .cancelled = source_cancelled,
    .dnd_drop_performed = source_dropped,
    .dnd_finished = source_finished,
    .action = (void *)ignore,
};

/* Pointer constraints and relative motion */

static void locked(void *data, struct zwp_locked_pointer_v1 *l) {
    ((struct client *)data)->locked = true;
}
static void unlocked(void *data, struct zwp_locked_pointer_v1 *l) {
    struct client *c = data;
    c->locked = false;
    c->unlocks++;
}
static const struct zwp_locked_pointer_v1_listener locked_listener = {
    .locked = locked,
    .unlocked = unlocked,
};

static void confined(void *data, struct zwp_confined_pointer_v1 *p) {
    ((struct client *)data)->confined = true;
}
static void unconfined(void *data, struct zwp_confined_pointer_v1 *p) {
    struct client *c = data;
    c->confined = false;
    c->unconfines++;
}
static const struct zwp_confined_pointer_v1_listener confined_listener = {
    .confined = confined,
    .unconfined = unconfined,
};

void client_lock_pointer(struct surface *s) {
    struct client *c = s->client;
    c->lock = zwp_pointer_constraints_v1_lock_pointer(c->constraints, s->wl, c->pointer, NULL,
        ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    zwp_locked_pointer_v1_add_listener(c->lock, &locked_listener, c);
}

void client_confine_pointer(struct surface *s, int x, int y, int w, int h) {
    struct client *c = s->client;
    struct wl_region *region = wl_compositor_create_region(c->compositor);
    wl_region_add(region, x, y, w, h);
    c->confine = zwp_pointer_constraints_v1_confine_pointer(c->constraints, s->wl, c->pointer,
        region, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    zwp_confined_pointer_v1_add_listener(c->confine, &confined_listener, c);
    wl_region_destroy(region);
    wl_surface_commit(s->wl); /* the region is double-buffered */
}

void client_constraint_destroy(struct client *c) {
    if (c->lock) zwp_locked_pointer_v1_destroy(c->lock);
    if (c->confine) zwp_confined_pointer_v1_destroy(c->confine);
    c->lock = NULL;
    c->confine = NULL;
    c->locked = c->confined = false;
}

static void relative_motion(void *data, struct zwp_relative_pointer_v1 *p, uint32_t hi,
                            uint32_t lo, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t ux,
                            wl_fixed_t uy) {
    struct client *c = data;
    c->rel_motions++;
    c->rel_x += wl_fixed_to_double(dx);
    c->rel_y += wl_fixed_to_double(dy);
}
static const struct zwp_relative_pointer_v1_listener relative_listener = {
    .relative_motion = relative_motion,
};

void client_relative_pointer(struct client *c) {
    c->relative = zwp_relative_pointer_manager_v1_get_relative_pointer(c->relative_manager,
                                                                       c->pointer);
    zwp_relative_pointer_v1_add_listener(c->relative, &relative_listener, c);
}

/* Output power */

static const struct zwlr_output_power_v1_listener power_listener = {
    .mode = (void *)ignore,
    .failed = (void *)ignore,
};

void client_output_power(struct client *c, bool on) {
    if (!c->power) {
        c->power = zwlr_output_power_manager_v1_get_output_power(c->power_manager, c->output);
        zwlr_output_power_v1_add_listener(c->power, &power_listener, c);
    }
    zwlr_output_power_v1_set_mode(c->power, on ? ZWLR_OUTPUT_POWER_V1_MODE_ON
                                               : ZWLR_OUTPUT_POWER_V1_MODE_OFF);
}

/* Input method, text input and virtual keyboard */

static void im_activate(void *data, struct zwp_input_method_v2 *im) {
    ((struct client *)data)->im_pending_active = true;
}
static void im_deactivate(void *data, struct zwp_input_method_v2 *im) {
    ((struct client *)data)->im_pending_active = false;
}
static void im_done(void *data, struct zwp_input_method_v2 *im) {
    struct client *c = data;
    c->im_active = c->im_pending_active;
    c->im_dones++;
}
static const struct zwp_input_method_v2_listener im_listener = {
    .activate = im_activate,
    .deactivate = im_deactivate,
    .surrounding_text = (void *)ignore,
    .text_change_cause = (void *)ignore,
    .content_type = (void *)ignore,
    .done = im_done,
    .unavailable = (void *)ignore,
};

static void grab_keymap(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
                        uint32_t format, int32_t fd, uint32_t size) {
    close(fd);
}
static void grab_key(void *data, struct zwp_input_method_keyboard_grab_v2 *g, uint32_t serial,
                     uint32_t time, uint32_t key, uint32_t state) {
    struct client *c = data;
    assert(key < TEST_KEYS);
    c->grab_keys++;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED) c->grab_presses_of[key]++;
    else c->grab_releases_of[key]++;
}
static void grab_modifiers(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
                           uint32_t serial, uint32_t depressed, uint32_t latched,
                           uint32_t lock, uint32_t group) {
    ((struct client *)data)->grab_mods = depressed;
}
static const struct zwp_input_method_keyboard_grab_v2_listener grab_listener = {
    .keymap = grab_keymap,
    .key = grab_key,
    .modifiers = grab_modifiers,
    .repeat_info = (void *)ignore,
};

void client_input_method(struct client *c) {
    c->im = zwp_input_method_manager_v2_get_input_method(c->im_manager, c->seat);
    zwp_input_method_v2_add_listener(c->im, &im_listener, c);
    c->grab = zwp_input_method_v2_grab_keyboard(c->im);
    zwp_input_method_keyboard_grab_v2_add_listener(c->grab, &grab_listener, c);
}

void client_commit_text(struct client *c, const char *text) {
    zwp_input_method_v2_commit_string(c->im, text);
    zwp_input_method_v2_commit(c->im, c->im_dones);
}

static void text_enter(void *data, struct zwp_text_input_v3 *t, struct wl_surface *s) {
    ((struct client *)data)->text_focus = s;
}
static void text_leave(void *data, struct zwp_text_input_v3 *t, struct wl_surface *s) {
    ((struct client *)data)->text_focus = NULL;
}
static void text_commit_string(void *data, struct zwp_text_input_v3 *t, const char *text) {
    struct client *c = data;
    snprintf(c->pending_commit, sizeof(c->pending_commit), "%s", text ? text : "");
}
static void text_done(void *data, struct zwp_text_input_v3 *t, uint32_t serial) {
    struct client *c = data;
    size_t used = strlen(c->committed);
    snprintf(c->committed + used, sizeof(c->committed) - used, "%s", c->pending_commit);
    c->pending_commit[0] = '\0';
    c->text_dones++;
}
static const struct zwp_text_input_v3_listener text_listener = {
    .enter = text_enter,
    .leave = text_leave,
    .preedit_string = (void *)ignore,
    .commit_string = text_commit_string,
    .delete_surrounding_text = (void *)ignore,
    .done = text_done,
};

void client_text_input(struct client *c) {
    c->text = zwp_text_input_manager_v3_get_text_input(c->text_manager, c->seat);
    zwp_text_input_v3_add_listener(c->text, &text_listener, c);
}

void client_text_enable(struct client *c) {
    zwp_text_input_v3_enable(c->text);
    zwp_text_input_v3_commit(c->text);
}

void client_virtual_keyboard(struct client *c) {
    c->vkbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(c->vkbd_manager, c->seat);
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *keymap = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
    assert(keymap);
    char *text = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t size = strlen(text) + 1;
    int fd = memfd_create("test-keymap", MFD_CLOEXEC);
    assert(fd >= 0 && write(fd, text, size) == (ssize_t)size);
    zwp_virtual_keyboard_v1_keymap(c->vkbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size);
    close(fd);
    free(text);
    xkb_keymap_unref(keymap);
    xkb_context_unref(ctx);
}

void client_virtual_key(struct client *c, uint32_t key, bool pressed) {
    zwp_virtual_keyboard_v1_key(c->vkbd, 1, key,
        pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
}

/* Foreign toplevel list and image copy capture */

static void handle_closed(void *data, struct ext_foreign_toplevel_handle_v1 *h) {}
static void handle_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *h,
                          const char *app_id) {
    struct client *c = data;
    for (int i = 0; i < c->nwindows; i++) {
        if (c->windows[i].handle == h)
            snprintf(c->windows[i].app_id, sizeof(c->windows[i].app_id), "%s", app_id);
    }
}
static const struct ext_foreign_toplevel_handle_v1_listener handle_listener = {
    .closed = handle_closed,
    .done = (void *)ignore,
    .title = (void *)ignore,
    .app_id = handle_app_id,
    .identifier = (void *)ignore,
};

static void list_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *list,
                          struct ext_foreign_toplevel_handle_v1 *h) {
    struct client *c = data;
    assert(c->nwindows < 8);
    c->windows[c->nwindows++].handle = h;
    ext_foreign_toplevel_handle_v1_add_listener(h, &handle_listener, c);
}
static const struct ext_foreign_toplevel_list_v1_listener list_listener = {
    .toplevel = list_toplevel,
    .finished = (void *)ignore,
};

void client_list_toplevels(struct client *c) {
    c->toplevel_list = wl_registry_bind(c->registry, c->toplevel_list_name,
                                        &ext_foreign_toplevel_list_v1_interface, 1);
    ext_foreign_toplevel_list_v1_add_listener(c->toplevel_list, &list_listener, c);
}

static void session_size(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t w,
                         uint32_t h) {
    struct capture *cap = data;
    cap->w = (int)w;
    cap->h = (int)h;
}
static void session_format(void *data, struct ext_image_copy_capture_session_v1 *s,
                           uint32_t format) {
    struct capture *cap = data;
    /* The first 32-bit format offered that the test can read. */
    if (!cap->has_format && (format == WL_SHM_FORMAT_XRGB8888 || format == WL_SHM_FORMAT_ARGB8888 ||
                             format == WL_SHM_FORMAT_XBGR8888 || format == WL_SHM_FORMAT_ABGR8888)) {
        cap->format = format;
        cap->has_format = true;
    }
}
static void session_done(void *data, struct ext_image_copy_capture_session_v1 *s) {
    ((struct capture *)data)->done = true;
}
static void session_stopped(void *data, struct ext_image_copy_capture_session_v1 *s) {
    ((struct capture *)data)->stopped = true;
}
static const struct ext_image_copy_capture_session_v1_listener session_listener = {
    .buffer_size = session_size,
    .shm_format = session_format,
    .dmabuf_device = (void *)ignore,
    .dmabuf_format = (void *)ignore,
    .done = session_done,
    .stopped = session_stopped,
};

static struct capture *new_capture(struct client *c, struct ext_image_capture_source_v1 *source) {
    struct capture *cap = calloc(1, sizeof(*cap));
    cap->client = c;
    cap->source = source;
    cap->session = ext_image_copy_capture_manager_v1_create_session(c->copy_manager, source, 0);
    ext_image_copy_capture_session_v1_add_listener(cap->session, &session_listener, cap);
    return cap;
}

struct capture *client_capture_output(struct client *c) {
    return new_capture(c, ext_output_image_capture_source_manager_v1_create_source(
        c->output_source_manager, c->output));
}

struct capture *client_capture_window(struct client *c, const char *app_id) {
    for (int i = c->nwindows - 1; i >= 0; i--) {
        if (strcmp(c->windows[i].app_id, app_id) == 0)
            return new_capture(c, ext_foreign_toplevel_image_capture_source_manager_v1_create_source(
                c->window_source_manager, c->windows[i].handle));
    }
    return NULL;
}

static void frame_ready(void *data, struct ext_image_copy_capture_frame_v1 *f) {
    ((struct capture *)data)->ready = true;
}
static void frame_failed(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason) {
    ((struct capture *)data)->failed = true;
}
static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
    .transform = (void *)ignore,
    .damage = (void *)ignore,
    .presentation_time = (void *)ignore,
    .ready = frame_ready,
    .failed = frame_failed,
};

static void release_frame(struct capture *cap) {
    if (cap->frame) ext_image_copy_capture_frame_v1_destroy(cap->frame);
    if (cap->buffer) wl_buffer_destroy(cap->buffer);
    if (cap->pixels) munmap(cap->pixels, cap->size);
    cap->frame = NULL;
    cap->buffer = NULL;
    cap->pixels = NULL;
    cap->ready = cap->failed = false;
}

void capture_frame(struct capture *cap) {
    assert(cap->done && cap->has_format && cap->w > 0 && cap->h > 0);
    release_frame(cap);
    cap->size = (size_t)cap->w * cap->h * 4;
    int fd = memfd_create("test-capture", MFD_CLOEXEC);
    assert(fd >= 0 && ftruncate(fd, cap->size) == 0);
    cap->pixels = mmap(NULL, cap->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(cap->pixels != MAP_FAILED);
    struct wl_shm_pool *pool = wl_shm_create_pool(cap->client->shm, fd, cap->size);
    cap->buffer = wl_shm_pool_create_buffer(pool, 0, cap->w, cap->h, cap->w * 4, cap->format);
    wl_shm_pool_destroy(pool);
    close(fd);
    cap->frame = ext_image_copy_capture_session_v1_create_frame(cap->session);
    ext_image_copy_capture_frame_v1_add_listener(cap->frame, &frame_listener, cap);
    ext_image_copy_capture_frame_v1_attach_buffer(cap->frame, cap->buffer);
    ext_image_copy_capture_frame_v1_damage_buffer(cap->frame, 0, 0, cap->w, cap->h);
    ext_image_copy_capture_frame_v1_capture(cap->frame);
}

void capture_destroy(struct capture *cap) {
    release_frame(cap);
    ext_image_copy_capture_session_v1_destroy(cap->session);
    ext_image_capture_source_v1_destroy(cap->source);
    free(cap);
}

static void destroy_optional(struct client *c) {
    client_constraint_destroy(c);
    if (c->relative) zwp_relative_pointer_v1_destroy(c->relative);
    if (c->power) zwlr_output_power_v1_destroy(c->power);
    if (c->grab) zwp_input_method_keyboard_grab_v2_release(c->grab);
    if (c->im) zwp_input_method_v2_destroy(c->im);
    if (c->text) zwp_text_input_v3_destroy(c->text);
    if (c->vkbd) zwp_virtual_keyboard_v1_destroy(c->vkbd);
    for (int i = 0; i < c->nwindows; i++)
        ext_foreign_toplevel_handle_v1_destroy(c->windows[i].handle);
    if (c->toplevel_list) ext_foreign_toplevel_list_v1_destroy(c->toplevel_list);
    if (c->constraints) zwp_pointer_constraints_v1_destroy(c->constraints);
    if (c->relative_manager) zwp_relative_pointer_manager_v1_destroy(c->relative_manager);
    if (c->power_manager) zwlr_output_power_manager_v1_destroy(c->power_manager);
    if (c->im_manager) zwp_input_method_manager_v2_destroy(c->im_manager);
    if (c->text_manager) zwp_text_input_manager_v3_destroy(c->text_manager);
    if (c->vkbd_manager) zwp_virtual_keyboard_manager_v1_destroy(c->vkbd_manager);
    if (c->output_source_manager)
        ext_output_image_capture_source_manager_v1_destroy(c->output_source_manager);
    if (c->window_source_manager)
        ext_foreign_toplevel_image_capture_source_manager_v1_destroy(c->window_source_manager);
    if (c->copy_manager) ext_image_copy_capture_manager_v1_destroy(c->copy_manager);
    if (c->output) wl_output_destroy(c->output);
}

/* Registry */

static void wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = { .ping = wm_ping };

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    struct client *c = data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !c->keyboard) {
        c->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(c->keyboard, &keyboard_listener, c);
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !c->pointer) {
        c->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(c->pointer, &pointer_listener, c);
    }
}
static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = (void *)ignore,
};

static void global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                   uint32_t version) {
    struct client *c = data;
#define BIND(field, type, v) \
    if (strcmp(iface, type##_interface.name) == 0) \
        c->field = wl_registry_bind(reg, name, &type##_interface, v)
    BIND(compositor, wl_compositor, 4);
    BIND(shm, wl_shm, 1);
    BIND(seat, wl_seat, 5);
    BIND(wm_base, xdg_wm_base, 3);
    BIND(layer_shell, zwlr_layer_shell_v1, 4);
    BIND(activation, xdg_activation_v1, 1);
    BIND(ddm, wl_data_device_manager, 3);
    BIND(power_manager, zwlr_output_power_manager_v1, 1);
    BIND(constraints, zwp_pointer_constraints_v1, 1);
    BIND(relative_manager, zwp_relative_pointer_manager_v1, 1);
    BIND(im_manager, zwp_input_method_manager_v2, 1);
    BIND(text_manager, zwp_text_input_manager_v3, 1);
    BIND(vkbd_manager, zwp_virtual_keyboard_manager_v1, 1);
    BIND(output_source_manager, ext_output_image_capture_source_manager_v1, 1);
    BIND(window_source_manager, ext_foreign_toplevel_image_capture_source_manager_v1, 1);
    BIND(copy_manager, ext_image_copy_capture_manager_v1, 1);
    if (!c->output && strcmp(iface, wl_output_interface.name) == 0)
        c->output = wl_registry_bind(reg, name, &wl_output_interface, 1);
    if (strcmp(iface, ext_foreign_toplevel_list_v1_interface.name) == 0)
        c->toplevel_list_name = name;
#undef BIND
    if (strcmp(iface, wl_seat_interface.name) == 0)
        wl_seat_add_listener(c->seat, &seat_listener, c);
    if (strcmp(iface, xdg_wm_base_interface.name) == 0)
        xdg_wm_base_add_listener(c->wm_base, &wm_listener, c);
}
static const struct wl_registry_listener registry_listener = {
    .global = global,
    .global_remove = (void *)ignore,
};

struct client *client_connect(const char *socket) {
    struct client *c = calloc(1, sizeof(*c));
    c->display = wl_display_connect(socket);
    if (!c->display) {
        free(c);
        return NULL;
    }
    c->registry = wl_display_get_registry(c->display);
    wl_registry_add_listener(c->registry, &registry_listener, c);
    return c;
}

bool client_ready(const struct client *c) {
    return c->compositor && c->shm && c->seat && c->keyboard && c->pointer && c->wm_base &&
           c->layer_shell && c->activation && c->ddm;
}

/* Frees the proxies without flushing, so the server only sees the connection
 * close, as when a client crashes. */
void client_disconnect(struct client *c) {
    destroy_optional(c);
    while (c->nsurfaces) surface_destroy(c->surfaces[c->nsurfaces - 1]);
    drop_offer(c);
    if (c->source) wl_data_source_destroy(c->source);
    if (c->data_device) wl_data_device_destroy(c->data_device);
    if (c->keyboard) wl_keyboard_destroy(c->keyboard);
    if (c->pointer) wl_pointer_destroy(c->pointer);
    if (c->seat) wl_seat_destroy(c->seat);
    if (c->ddm) wl_data_device_manager_destroy(c->ddm);
    if (c->activation) xdg_activation_v1_destroy(c->activation);
    if (c->layer_shell) zwlr_layer_shell_v1_destroy(c->layer_shell);
    if (c->wm_base) xdg_wm_base_destroy(c->wm_base);
    if (c->shm) wl_shm_destroy(c->shm);
    if (c->compositor) wl_compositor_destroy(c->compositor);
    wl_registry_destroy(c->registry);
    wl_display_disconnect(c->display);
    free(c);
}

/* Surfaces */

static struct surface *new_surface(struct client *c) {
    struct surface *s = calloc(1, sizeof(*s));
    s->client = c;
    s->wl = wl_compositor_create_surface(c->compositor);
    assert(c->nsurfaces < 16);
    c->surfaces[c->nsurfaces++] = s;
    if (!c->data_device) {
        c->data_device = wl_data_device_manager_get_data_device(c->ddm, c->seat);
        wl_data_device_add_listener(c->data_device, &data_device_listener, c);
    }
    return s;
}

struct surface *client_toplevel(struct client *c, const char *app_id) {
    struct surface *s = new_surface(c);
    s->xdg = xdg_wm_base_get_xdg_surface(c->wm_base, s->wl);
    xdg_surface_add_listener(s->xdg, &xdg_listener, s);
    s->toplevel = xdg_surface_get_toplevel(s->xdg);
    xdg_toplevel_add_listener(s->toplevel, &toplevel_listener, s);
    xdg_toplevel_set_app_id(s->toplevel, app_id);
    wl_surface_commit(s->wl);
    return s;
}

struct surface *client_popup(struct surface *parent, int anchor_x, int anchor_y,
                             int w, int h, uint32_t adjust) {
    struct client *c = parent->client;
    struct surface *s = new_surface(c);
    s->xdg = xdg_wm_base_get_xdg_surface(c->wm_base, s->wl);
    xdg_surface_add_listener(s->xdg, &xdg_listener, s);
    s->positioner = xdg_wm_base_create_positioner(c->wm_base);
    xdg_positioner_set_size(s->positioner, w, h);
    xdg_positioner_set_anchor_rect(s->positioner, anchor_x, anchor_y, 1, 1);
    xdg_positioner_set_anchor(s->positioner, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
    xdg_positioner_set_gravity(s->positioner, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(s->positioner, adjust);
    s->popup = xdg_surface_get_popup(s->xdg, parent->xdg, s->positioner);
    xdg_popup_add_listener(s->popup, &popup_listener, s);
    wl_surface_commit(s->wl);
    return s;
}

struct surface *client_layer(struct client *c, uint32_t anchor, int w, int h,
                             int exclusive, uint32_t keyboard) {
    struct surface *s = new_surface(c);
    s->layer = zwlr_layer_shell_v1_get_layer_surface(c->layer_shell, s->wl, NULL,
                                                     ZWLR_LAYER_SHELL_V1_LAYER_TOP, "test");
    zwlr_layer_surface_v1_add_listener(s->layer, &layer_listener, s);
    zwlr_layer_surface_v1_set_anchor(s->layer, anchor);
    zwlr_layer_surface_v1_set_size(s->layer, w, h);
    zwlr_layer_surface_v1_set_exclusive_zone(s->layer, exclusive);
    zwlr_layer_surface_v1_set_keyboard_interactivity(s->layer, keyboard);
    wl_surface_commit(s->wl);
    return s;
}

void surface_unmap(struct surface *s) {
    wl_surface_attach(s->wl, NULL, 0, 0);
    wl_surface_commit(s->wl);
}

void surface_destroy(struct surface *s) {
    if (s->popup) xdg_popup_destroy(s->popup);
    if (s->positioner) xdg_positioner_destroy(s->positioner);
    if (s->toplevel) xdg_toplevel_destroy(s->toplevel);
    if (s->xdg) xdg_surface_destroy(s->xdg);
    if (s->layer) zwlr_layer_surface_v1_destroy(s->layer);
    if (s->buffer) wl_buffer_destroy(s->buffer);
    wl_surface_destroy(s->wl);
    struct client *c = s->client;
    for (int i = 0; i < c->nsurfaces; i++) {
        if (c->surfaces[i] != s) continue;
        memmove(&c->surfaces[i], &c->surfaces[i + 1],
                (--c->nsurfaces - i) * sizeof(*c->surfaces));
        break;
    }
    free(s);
}

void client_start_drag(struct client *c, struct surface *origin, uint32_t serial) {
    c->source_cancelled = c->source_dropped = c->source_finished = c->source_sent = false;
    c->source = wl_data_device_manager_create_data_source(c->ddm);
    wl_data_source_add_listener(c->source, &source_listener, c);
    wl_data_source_offer(c->source, TEST_MIME);
    wl_data_source_set_actions(c->source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    wl_data_device_start_drag(c->data_device, c->source, origin->wl, NULL, serial);
}

void client_source_destroy(struct client *c) {
    wl_data_source_destroy(c->source);
    c->source = NULL;
}

static void token_done(void *data, struct xdg_activation_token_v1 *t, const char *token) {
    struct client *c = data;
    snprintf(c->token, sizeof(c->token), "%s", token);
    xdg_activation_token_v1_destroy(t);
}
static const struct xdg_activation_token_v1_listener token_listener = { .done = token_done };

void client_request_token(struct client *c) {
    c->token[0] = '\0';
    struct xdg_activation_token_v1 *t = xdg_activation_v1_get_activation_token(c->activation);
    xdg_activation_token_v1_add_listener(t, &token_listener, c);
    xdg_activation_token_v1_commit(t);
}
