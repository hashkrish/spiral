#ifndef SPIRAL_TEST_CLIENT_H
#define SPIRAL_TEST_CLIENT_H

/* A small Wayland client for test_compositor. It runs on the same thread as the
 * server, so nothing here may block; test_compositor.c pumps both sides. */

#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "input-method-unstable-v2-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define TEST_MIME "text/plain"

struct client;

struct surface {
    struct client *client;
    struct wl_surface *wl;
    struct xdg_surface *xdg;
    struct xdg_toplevel *toplevel;
    struct xdg_popup *popup;
    struct xdg_positioner *positioner;
    struct zwlr_layer_surface_v1 *layer;
    struct wl_buffer *buffer;
    int buf_w, buf_h;
    int configures;
    int x, y; /* popup position, relative to its parent */
    int w, h; /* size from the last configure */
    bool fullscreen, activated;
    bool close_requested, popup_done, closed;
    uint32_t color; /* XRGB fill of the next new buffer; 0 is black */
};

#define TEST_KEYS 256

/* One capture session with at most one frame in flight. */
struct capture {
    struct client *client;
    struct ext_image_capture_source_v1 *source;
    struct ext_image_copy_capture_session_v1 *session;
    struct ext_image_copy_capture_frame_v1 *frame;
    struct wl_buffer *buffer;
    uint32_t *pixels;
    size_t size;
    int w, h;
    uint32_t format;
    bool has_format, done, stopped, ready, failed;
};

struct client {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;
    struct xdg_wm_base *wm_base;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct xdg_activation_v1 *activation;
    struct wl_data_device_manager *ddm;
    struct wl_data_device *data_device;

    struct wl_surface *kb_focus;
    int kb_enters, kb_leaves, keys;
    uint32_t last_key; /* keys counts presses only */
    int releases, orphan_releases; /* orphan: no press or enter announced the key */
    int presses_of[TEST_KEYS], releases_of[TEST_KEYS], entered_of[TEST_KEYS];
    bool down[TEST_KEYS];

    struct wl_surface *ptr_focus;
    double ptr_x, ptr_y;
    int ptr_enters, ptr_motions, buttons;
    uint32_t button_serial;

    /* Drag target side */
    struct wl_data_offer *offer;
    struct wl_surface *drag_over;
    bool offer_has_mime;
    int drag_enters, drag_leaves, drops;

    /* Drag source side */
    struct wl_data_source *source;
    bool source_cancelled, source_dropped, source_finished, source_sent;

    char token[128];

    /* Optional globals; a test that needs one checks it is there. */
    struct wl_output *output;
    struct zwlr_output_power_manager_v1 *power_manager;
    struct zwlr_output_power_v1 *power;
    struct zwp_pointer_constraints_v1 *constraints;
    struct zwp_relative_pointer_manager_v1 *relative_manager;
    struct zwp_input_method_manager_v2 *im_manager;
    struct zwp_text_input_manager_v3 *text_manager;
    struct zwp_virtual_keyboard_manager_v1 *vkbd_manager;
    struct ext_output_image_capture_source_manager_v1 *output_source_manager;
    struct ext_foreign_toplevel_image_capture_source_manager_v1 *window_source_manager;
    struct ext_image_copy_capture_manager_v1 *copy_manager;
    uint32_t toplevel_list_name; /* bound only when a test asks */

    struct zwp_locked_pointer_v1 *lock;
    struct zwp_confined_pointer_v1 *confine;
    bool locked, confined;
    int unlocks, unconfines;
    struct zwp_relative_pointer_v1 *relative;
    int rel_motions;
    double rel_x, rel_y;

    struct zwp_input_method_v2 *im;
    struct zwp_input_method_keyboard_grab_v2 *grab;
    bool im_active, im_pending_active;
    int im_dones, grab_keys;
    int grab_presses_of[TEST_KEYS], grab_releases_of[TEST_KEYS];
    uint32_t grab_mods;

    struct zwp_text_input_v3 *text;
    struct wl_surface *text_focus;
    char committed[64], pending_commit[64];
    int text_dones;

    struct zwp_virtual_keyboard_v1 *vkbd;

    struct ext_foreign_toplevel_list_v1 *toplevel_list;
    struct {
        struct ext_foreign_toplevel_handle_v1 *handle;
        char app_id[64];
    } windows[8];
    int nwindows;

    struct surface *surfaces[16];
    int nsurfaces;
    bool dropped; /* the current offer has been dropped here */
};

struct client *client_connect(const char *socket);
void client_disconnect(struct client *c);
bool client_ready(const struct client *c); /* all needed globals are bound */

struct surface *client_toplevel(struct client *c, const char *app_id);
struct surface *client_popup(struct surface *parent, int anchor_x, int anchor_y,
                             int w, int h, uint32_t adjust);
struct surface *client_layer(struct client *c, uint32_t anchor, int w, int h,
                             int exclusive, uint32_t keyboard);
void surface_unmap(struct surface *s);
void surface_destroy(struct surface *s);

void client_start_drag(struct client *c, struct surface *origin, uint32_t serial);
void client_source_destroy(struct client *c);
void client_request_token(struct client *c);

void client_lock_pointer(struct surface *s);
void client_confine_pointer(struct surface *s, int x, int y, int w, int h);
void client_constraint_destroy(struct client *c);
void client_relative_pointer(struct client *c);
void client_output_power(struct client *c, bool on);

void client_input_method(struct client *c); /* with a keyboard grab */
void client_commit_text(struct client *c, const char *text);
void client_text_input(struct client *c);
void client_text_enable(struct client *c);
void client_virtual_keyboard(struct client *c);
void client_virtual_key(struct client *c, uint32_t key, bool pressed);

void client_list_toplevels(struct client *c);
struct capture *client_capture_output(struct client *c);
struct capture *client_capture_window(struct client *c, const char *app_id);
void capture_frame(struct capture *cap); /* needs session done */
void capture_destroy(struct capture *cap);

#endif
