#ifndef SPIRAL_INTERNAL_H
#define SPIRAL_INTERNAL_H

/* Calls between the compositor core, seat, keys, window and output files.
 * Declarations also used elsewhere live in spiral_compositor.h. */

#include "spiral_compositor.h"
#include <xkbcommon/xkbcommon.h>

/* spiral_compositor.c */
void spiral_refresh_widgets(struct spiral_server *server);
void spiral_refresh_and_rank(struct spiral_server *server);
int spiral_visible_count(const struct spiral_server *server);
void spiral_select_rank(struct spiral_server *server, int rank, bool keyboard);
void spiral_clear_prompt_feedback(struct spiral_server *server);
void spiral_set_prompt(struct spiral_server *server, bool active);
void spiral_maybe_auto_add_apps(struct spiral_server *server, bool force);
void spiral_show_home(struct spiral_server *server);
void spiral_show_settings(struct spiral_server *server);
time_t spiral_monotonic_seconds(void);
void spiral_apply_app_result(struct spiral_server *server, struct spiral_app_result res);
void spiral_reload_config(struct spiral_server *server);
void spiral_apply_settings_changes(struct spiral_server *server, unsigned chg);
void spiral_activate_widget_cell(struct spiral_server *server, int widget_idx);
void spiral_render_buffers_if_dirty(struct spiral_server *server);
void spiral_adjust_priority(struct spiral_server *server, int idx, bool pin);
void spiral_apply_prompt(struct spiral_server *server);
void spiral_activate_search_rank(struct spiral_server *server, int rank);

/* spiral_sub.c: the Home sub-spirals */
void spiral_why_open(struct spiral_server *server, int widget_idx);
void spiral_actions_offer(struct spiral_server *server, const struct spiral_llm_response *res);
int spiral_sub_count(const struct spiral_server *server);
void spiral_sub_close(struct spiral_server *server);
void spiral_sub_activate(struct spiral_server *server, int rank);
struct wlr_buffer *spiral_sub_render(struct spiral_server *server, int width, int height);
void spiral_launch_app(struct spiral_server *server, const char *exec);

/* spiral_pointer.c */
void spiral_pointer_init(struct spiral_server *server);
void spiral_pointer_finish(struct spiral_server *server);
void spiral_pointer_add_device(struct spiral_server *server, struct wlr_input_device *dev);
void spiral_pointer_apply_config(struct spiral_server *server);
bool spiral_pointer_locked(const struct spiral_server *server);
double spiral_pointer_scroll_factor(struct spiral_server *server,
                                    const struct wlr_pointer_axis_event *ev);
/* Sends relative motion. False if the pointer is locked; confinement trims dx/dy. */
bool spiral_pointer_motion(struct spiral_server *server, uint32_t time_msec,
                           double *dx, double *dy, double unaccel_dx, double unaccel_dy);

/* spiral_seat.c */
struct wlr_surface *surface_under_cursor(struct spiral_server *server, double *sx, double *sy);
void spiral_toast_bad_keymap(struct spiral_server *server);
bool spiral_configure_keyboard(struct spiral_server *server, struct wlr_keyboard *wlr_kb);
void spiral_seat_init(struct spiral_server *server);
void spiral_seat_finish(struct spiral_server *server);

/* spiral_keys.c */
bool spiral_handle_keybinding(struct spiral_server *server, uint32_t mods, uint32_t keycode,
                              xkb_keysym_t sym);

/* spiral_window.c */
struct wlr_surface *spiral_tl_surface(const struct spiral_toplevel *tl);
const char *spiral_tl_app_id(const struct spiral_toplevel *tl);
const char *spiral_tl_title(const struct spiral_toplevel *tl);
void spiral_tl_set_activated(struct spiral_toplevel *tl, bool activated);
void spiral_tl_close(struct spiral_toplevel *tl);
bool spiral_match_widget_toplevel(const struct spiral_config *cfg,
                                  int widget_idx,
                                  const struct spiral_toplevel *tl);
void spiral_record_focus_dwell(struct spiral_server *server, struct spiral_toplevel *tl);
int spiral_window_init(struct spiral_server *server);
void spiral_window_finish(struct spiral_server *server);

/* spiral_output.c */
void spiral_apply_output_scales(struct spiral_server *server);
void spiral_output_init(struct spiral_server *server);
void spiral_output_finish(struct spiral_server *server);

#endif /* SPIRAL_INTERNAL_H */
