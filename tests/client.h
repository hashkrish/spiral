#ifndef SPIRAL_TEST_CLIENT_H
#define SPIRAL_TEST_CLIENT_H

/* A small Wayland client for test_compositor. It runs on the same thread as the
 * server, so nothing here may block; test_compositor.c pumps both sides. */

#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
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

#endif
