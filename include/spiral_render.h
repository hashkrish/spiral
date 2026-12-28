#ifndef SPIRAL_RENDER_H
#define SPIRAL_RENDER_H

#include "spiral_config.h"
#include "spiral_ds.h"
#include "spiral_layout.h"
#include "spiral_learner.h"
#include "spiral_settings.h"
#include "spiral_widgets.h"
#include <cairo/cairo.h>
#include <stdbool.h>
#include <wlr/types/wlr_buffer.h>

struct spiral_render_state {
    const struct spiral_config *cfg;
    const struct spiral_layout *layout;
    const struct spiral_learner *learner;
    const struct spiral_widget_store *widgets;
    int active_rank;          /* Hovered or keyboard-selected rank, or -1 */
    bool active_is_keyboard;  /* Subtle distinction for kbd focus ring */
    bool running_flags[SPIRAL_MAX_WIDGETS];
    const char *prompt_text; /* NULL unless editing the center cell */
    const char *prompt_feedback;
    bool llm_busy;
};

/* Render any Spiral Design System screen into a new wlr_buffer (caller calls wlr_buffer_drop). */
struct wlr_buffer *spiral_render_screen_buffer(int width, int height,
                                               const struct spiral_config *cfg,
                                               const struct spiral_layout *layout,
                                               const struct spiral_screen_spec *screen);

/* Device pixels per logical pixel for every buffer rendered afterwards. */
void spiral_render_set_scale(double scale);

/* A single notification tile on a transparent background. */
struct wlr_buffer *spiral_render_toast(int side, const struct spiral_config *cfg,
                                       const struct spiral_tile_spec *tile);

/* Render the Home spiral UI into a new wlr_buffer (caller calls wlr_buffer_drop). */
struct wlr_buffer *spiral_render_home(const struct spiral_render_state *state);

/* Render the Settings app directly onto a Cairo context or into a wlr_buffer. */
void spiral_render_settings_cairo(cairo_t *cr, int width, int height,
                                  const struct spiral_config *cfg,
                                  struct spiral_settings *settings);
struct wlr_buffer *spiral_render_settings(int width, int height,
                                          const struct spiral_config *cfg,
                                          struct spiral_settings *settings);

#endif /* SPIRAL_RENDER_H */
