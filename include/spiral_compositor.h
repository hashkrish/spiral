#ifndef SPIRAL_COMPOSITOR_H
#define SPIRAL_COMPOSITOR_H

#include "spiral_actions.h"
#include "spiral_apps.h"
#include "spiral_config.h"
#include "spiral_layout.h"
#include "spiral_learner.h"
#include "spiral_llm.h"
#include "spiral_search.h"
#include "spiral_settings.h"
#include "spiral_weather.h"
#include "spiral_widgets.h"
#include <stdbool.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>

struct spiral_server;
struct spiral_bus;
struct spiral_mediakeys;
struct wlr_ext_foreign_toplevel_handle_v1;
struct wlr_ext_image_capture_source_v1;
struct spiral_ime;
struct wlr_idle_inhibit_manager_v1;
struct wlr_output_power_manager_v1;
struct wlr_layer_shell_v1;
struct wlr_layer_surface_v1;
struct wlr_xwayland;
struct wlr_xwayland_surface;

struct spiral_output {
    struct wl_list link;
    struct spiral_server *server;
    struct wlr_output *wlr_output;
    struct wlr_scene_output *scene_output;
    struct wl_listener frame;
    struct wl_listener request_state;
    struct wl_listener destroy;
    int width;
    int height;
    struct wlr_box usable; /* Area left after layer-shell exclusive zones */
    bool powered_off; /* by Spiral: idle or output power protocol */
};

struct spiral_toplevel {
    struct wl_list link;
    struct spiral_server *server;
    struct wlr_xdg_toplevel *xdg_toplevel;  /* NULL for X11 windows */
    struct wlr_xwayland_surface *xsurface;  /* NULL for Wayland windows */
    struct wlr_scene_tree *scene_tree;      /* X11: only while mapped */
    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener request_fullscreen;
    struct wl_listener set_title;
    struct wl_listener set_app_id;
    /* X11 only */
    struct wl_listener associate;
    struct wl_listener dissociate;
    struct wl_listener request_configure;
    struct wl_listener request_activate;
    struct wl_listener set_geometry;
    /* spiral_capture.c: set while mapped, the scene only while captured */
    struct wlr_ext_foreign_toplevel_handle_v1 *capture_handle;
    struct wlr_scene *capture_scene;
    struct wlr_ext_image_capture_source_v1 *capture_source;
    int widget_idx; /* -1 if unknown */
    bool mapped;
    time_t focus_start;
    uint64_t mru; /* switcher order: last activation, 0 = never */
    uint64_t seq;
    /* Switcher tile, filled when first shown */
    bool meta_done;
    char app_name[SPIRAL_STR_SMALL];
    char icon_path[SPIRAL_STR_LONG];
};

struct spiral_layer {
    struct wl_list link;
    struct spiral_server *server;
    struct wlr_layer_surface_v1 *layer_surface;
    struct wlr_scene_layer_surface_v1 *scene;
    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener new_popup;
};

#define SPIRAL_KEY_BYTES 96 /* one bit per evdev keycode, up to KEY_CNT */

struct spiral_keyboard {
    struct wl_list link;
    struct spiral_server *server;
    struct wlr_keyboard *wlr_keyboard;
    struct wl_listener modifiers;
    struct wl_listener key;
    struct wl_listener destroy;
    uint8_t ime_keys[SPIRAL_KEY_BYTES]; /* presses sent to the input method */
};

enum spiral_home_view {
    HOME_TILES = 0,
    HOME_WHY,     /* "Why here" sub-spiral */
    HOME_CONFIRM  /* AI actions waiting for the user */
};

/* Alt+Tab. `open` while Alt is held; `visible` once the spiral is on screen.
 * The home/settings/app flags below are left alone, so cancel is just hiding it. */
struct spiral_switcher {
    bool open, visible, dirty;
    bool drag; /* opened during drag-and-drop: windows switch at once */
    bool active_is_keyboard;
    int rank;
    struct spiral_toplevel *selected;
    struct spiral_toplevel *origin;
    struct wlr_keyboard *keyboard;
    struct spiral_layout layout;
    struct wlr_scene_buffer *node;
    struct wl_event_source *timer;
    uint32_t swallow[16]; /* keys whose release no client should see */
    int swallow_count;
};

struct spiral_server {
    struct wl_display *wl_display;
    struct wl_event_loop *event_loop;
    struct wlr_backend *backend;
    struct wlr_session *session; /* NULL when nested or headless */
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_scene *scene;
    struct wlr_scene_output_layout *scene_layout;

    struct wlr_scene_tree *app_tree;
    struct wlr_scene_tree *overlay_tree;
    struct wlr_scene_buffer *home_buffer_node;
    struct wlr_scene_buffer *settings_buffer_node;
    struct wlr_scene_buffer *app_buffer_node;

    struct wlr_xdg_shell *xdg_shell;
    struct wlr_xdg_decoration_manager_v1 *deco_mgr;
    struct wl_listener new_xdg_toplevel;
    struct wl_listener new_xdg_popup;
    struct wl_listener new_decoration;

    struct wlr_cursor *cursor;
    struct wlr_xcursor_manager *cursor_mgr;
    struct wl_listener cursor_motion;
    struct wl_listener cursor_motion_absolute;
    struct wl_listener cursor_button;
    struct wl_listener cursor_axis;
    struct wl_listener cursor_frame;

    struct wlr_seat *seat;
    struct wl_listener new_input;
    struct wl_listener request_cursor;
    struct wl_listener request_set_selection;
    struct wl_listener request_set_primary_selection;
    struct wl_listener request_start_drag;
    struct wl_listener start_drag;
    struct wl_listener drag_destroy;
    struct wl_list keyboards;
    struct spiral_pointer *pointer; /* spiral_pointer.c */

    struct wlr_output_layout *output_layout;
    struct wl_list outputs;
    struct wl_listener new_output;

    struct wl_list toplevels;
    struct spiral_toplevel *focused;
    struct spiral_switcher switcher;
    uint64_t focus_serial;
    uint64_t window_serial;

    struct wl_event_source *refresh_timer;
    struct wl_event_source *save_timer;
    struct wl_event_source *child_timer;

    /* Spiral state */
    struct spiral_config cfg;
    struct spiral_layout layout;
    struct spiral_widget_store widgets;
    struct spiral_learner learner;
    struct spiral_llm_client llm;
    struct spiral_settings settings;
    struct spiral_app_state app;
    struct spiral_universal_search search;
    struct spiral_notify_store notify;
    struct spiral_weather weather;

    /* Scene order, bottom to top: background and bottom layers, app_tree,
     * x_popup_tree, overlay_tree, top and overlay layers, ime_tree (input
     * method popups), toast_tree, drag_tree, lock_tree. */
    struct wlr_scene_tree *layer_tree[4];
    struct wlr_scene_tree *x_popup_tree;
    struct wlr_scene_tree *ime_tree;
    struct wlr_scene_tree *toast_tree;
    struct wlr_scene_tree *drag_tree; /* follows the cursor */
    struct wlr_scene_tree *lock_tree;

    struct wlr_layer_shell_v1 *layer_shell;
    struct wl_listener new_layer_surface;
    struct wl_list layers;
    struct spiral_layer *layer_focus;

    struct wlr_xwayland *xwayland;
    struct wl_listener xwayland_ready;
    struct wl_listener new_xwayland_surface;

    struct wl_listener layout_change;
    struct wlr_idle_inhibit_manager_v1 *idle_inhibit;

    /* Built-in lock screen */
    bool locked;
    bool lock_dirty;
    bool lock_failed;
    struct wlr_scene_rect *lock_rect;
    struct wlr_scene_buffer *lock_buffer_node;
    char lock_password[256];
    size_t lock_len;
    int auth_fd; /* -1 unless a password check is running */
    struct wl_event_source *auth_source;

    /* Display power (spiral_power.c) and media keys (spiral_mediakeys.c) */
    struct wlr_output_power_manager_v1 *power_manager;
    struct wl_listener power_set_mode;
    struct wl_listener session_active;
    uint32_t swallowed[8]; /* presses that only woke the screen */
    time_t awake_since; /* restarts the screen-off countdown only, not the lock timer */
    struct spiral_mediakeys *mediakeys;

    struct spiral_ime *ime;
    struct spiral_bus *bus;
    struct wlr_scene_buffer *toast_node;
    struct wl_event_source *toast_timer;
    uint32_t toast_id;
    uint32_t toast_resume; /* critical notification to show again after a brief message */
    struct wl_event_source *notify_save_timer;
    bool notify_save_pending;

    bool home_visible;
    bool home_dirty;
    bool settings_visible;
    bool settings_dirty;
    bool app_visible;
    bool app_dirty;
    bool app_return_to_settings;
    int selected_rank;
    bool pointer_on_cell;
    bool active_is_keyboard;
    bool pending_g;
    int last_launched_widget;
    int max_cells_override; /* --max-cells, kept across config reloads */
    struct wlr_xdg_activation_v1 *activation;
    struct wl_listener request_activate;
    char launch_token[128];
    pid_t launch_session;
    time_t launch_deadline;
    time_t last_llm_sync;
    time_t last_auto_add_scan;
    bool auto_add_dirty;
    time_t last_input_ts;
    time_t idle_since;
    bool is_idle;

    bool prompt_active;
    char prompt_buf[SPIRAL_STR_MED];
    size_t prompt_len;
    uint64_t prompt_response_id;
    char prompt_feedback[SPIRAL_STR_LONG];

    enum spiral_home_view home_view;
    int sub_rank;
    int why_widget_idx;
    struct spiral_reason why_reasons[SPIRAL_MAX_REASONS];
    size_t why_reason_count;
    struct spiral_action actions[SPIRAL_MAX_ACTIONS];
    size_t action_count;
    char actions_summary[SPIRAL_STR_LONG];
    uint64_t actions_prompt_id; /* 0 = a reply may no longer offer actions */
    int64_t actions_armed_ms;

    const char *startup_cmd;
    char socket_name[64];
    bool quit_requested;
};

int spiral_server_init(struct spiral_server *server,
                       const char *config_path,
                       int max_cells_override,
                       const char *startup_cmd,
                       bool open_settings,
                       const char *initial_app);
int spiral_server_run(struct spiral_server *server);
void spiral_server_destroy(struct spiral_server *server);

/* Shared between the compositor source files. */
struct spiral_output *spiral_primary_output(struct spiral_server *server);
void spiral_redraw(struct spiral_server *server);
bool spiral_app_view(const struct spiral_server *server); /* a client window is shown */
bool spiral_client_view(const struct spiral_server *server); /* same, ignoring the switcher */
void spiral_show_app(struct spiral_server *server, enum spiral_app_kind kind);
void spiral_focus_toplevel(struct spiral_server *server, struct spiral_toplevel *tl);
bool spiral_grant_focus(struct spiral_server *server, struct spiral_toplevel *tl, pid_t pid);
void spiral_toplevel_unmapped(struct spiral_server *server, struct spiral_toplevel *tl);
void spiral_fit_toplevel(struct spiral_server *server, struct spiral_toplevel *tl);
void spiral_update_visibility(struct spiral_server *server);
void spiral_restore_keyboard_focus(struct spiral_server *server);
void spiral_keyboard_enter(struct spiral_server *server, struct wlr_surface *surface);
void spiral_pointer_update(struct spiral_server *server); /* pointer constraint state */
void spiral_popup_setup(struct spiral_server *server, struct wlr_xdg_popup *popup,
                        struct wlr_scene_tree *parent);
void spiral_set_scene_buffer(struct spiral_server *server, struct wlr_scene_buffer **node,
                             struct wlr_scene_tree *tree, struct wlr_buffer *buf,
                             int x, int y, int w, int h);

/* spiral_switcher_view.c */
void spiral_switcher_init(struct spiral_server *server);
void spiral_switcher_finish(struct spiral_server *server);
void spiral_switcher_open(struct spiral_server *server, bool backward);
void spiral_switcher_show_now(struct spiral_server *server);
void spiral_switcher_select(struct spiral_server *server, int rank, bool keyboard);
int spiral_switcher_count(struct spiral_server *server);
void spiral_switcher_commit(struct spiral_server *server);
void spiral_switcher_cancel(struct spiral_server *server);
void spiral_switcher_close_selected(struct spiral_server *server);
void spiral_switcher_windows_changed(struct spiral_server *server,
                                     const struct spiral_toplevel *gone);
void spiral_switcher_modifiers(struct spiral_server *server, struct wlr_keyboard *kb);
void spiral_switcher_swallow_key(struct spiral_server *server, uint32_t keycode);
bool spiral_switcher_unswallow_key(struct spiral_server *server, uint32_t keycode);
void spiral_switcher_motion(struct spiral_server *server);
void spiral_switcher_click(struct spiral_server *server, uint32_t button);
void spiral_switcher_render(struct spiral_server *server);

/* spiral_toast.c: a popup from Spiral itself, not stored in the inbox. */
void spiral_toast_message(struct spiral_server *server, const char *title,
                          const char *body, bool alert);

/* spiral_layer.c */
void spiral_layer_init(struct spiral_server *server);
void spiral_layer_finish(struct spiral_server *server);
void spiral_arrange_outputs(struct spiral_server *server);
void spiral_layers_output_destroyed(struct spiral_server *server, struct wlr_output *output);
bool spiral_layer_takes_keyboard(const struct spiral_layer *layer);

/* spiral_xwayland.c */
void spiral_xwayland_init(struct spiral_server *server, struct wlr_compositor *compositor);
void spiral_xwayland_finish(struct spiral_server *server);

/* spiral_ime.c: input method relay and its virtual keyboard */
void spiral_ime_init(struct spiral_server *server);
void spiral_ime_finish(struct spiral_server *server);
bool spiral_ime_grabbing(const struct spiral_server *server); /* keys go to the method */
void spiral_ime_send_key(struct spiral_server *server, struct wlr_keyboard *kb,
                         const struct wlr_keyboard_key_event *ev);
bool spiral_ime_modifiers(struct spiral_server *server, struct wlr_keyboard *kb);
void spiral_ime_lock(struct spiral_server *server);

/* spiral_lock.c */
void spiral_lock(struct spiral_server *server);
void spiral_lock_key(struct spiral_server *server, uint32_t mods, uint32_t keysym);
void spiral_lock_render(struct spiral_server *server);
void spiral_lock_geometry(struct spiral_server *server);
void spiral_lock_finish(struct spiral_server *server);

/* spiral_toast.c */
void spiral_notifications_changed(struct spiral_server *server, uint32_t new_id);
/* Write the history soon, off the input and rendering path. */
void spiral_notifications_persist(struct spiral_server *server);
/* Redraw the toast in place, keeping its timeout. */
void spiral_toast_refresh(struct spiral_server *server);
/* One-shot focus grant for a client the user just asked to act. */
const char *spiral_issue_activation(struct spiral_server *server);
void spiral_toast_hide(struct spiral_server *server);
bool spiral_toast_click(struct spiral_server *server, double x, double y, bool details);
void spiral_toast_finish(struct spiral_server *server);

/* spiral_bus.c: notification service and logind (sleep and lock signals) */
void spiral_bus_init(struct spiral_server *server);
void spiral_bus_dispatch(struct spiral_server *server);
void spiral_bus_finish(struct spiral_server *server);
/* Asynchronous logind calls; false if there is no system bus to ask. */
bool spiral_bus_set_brightness(struct spiral_server *server, const char *name, uint32_t value);
bool spiral_bus_power(struct spiral_server *server, const char *method);

/* spiral_mediakeys.c */
bool spiral_mediakeys_key(struct spiral_server *server, const struct spiral_keyboard *kb,
                          uint32_t keycode, bool pressed,
                          const uint32_t *syms, int nsyms);
void spiral_mediakeys_stop(struct spiral_server *server);
void spiral_mediakeys_keyboard_destroyed(struct spiral_server *server,
                                         const struct spiral_keyboard *kb);
void spiral_mediakeys_finish(struct spiral_server *server);

/* spiral_power.c */
void spiral_power_init(struct spiral_server *server);
void spiral_power_finish(struct spiral_server *server);
bool spiral_power_wake(struct spiral_server *server);
void spiral_power_activity(struct spiral_server *server);
void spiral_power_tick(struct spiral_server *server, time_t now);
void spiral_power_swallow(struct spiral_server *server, uint32_t code, bool button);
bool spiral_power_release(struct spiral_server *server, uint32_t code, bool button);

#endif /* SPIRAL_COMPOSITOR_H */
