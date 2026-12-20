#ifndef SPIRAL_UI_H
#define SPIRAL_UI_H

#include "spiral_ds.h"
#include <cairo/cairo.h>
#include <pango/pangocairo.h>

struct spiral_ui_rgb {
    double r;
    double g;
    double b;
};

struct spiral_ui_rgb spiral_ui_hex_rgb(const char *hex);
struct spiral_ui_rgb spiral_ui_contrast_ink(struct spiral_ui_rgb bg);
struct spiral_ui_rgb spiral_ui_lerp_rgb(struct spiral_ui_rgb a, struct spiral_ui_rgb b, double t);

void spiral_ui_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r);
void spiral_ui_shape_path(cairo_t *cr, enum spiral_cell_shape shape,
                          double x, double y, double w, double h, double r);
void spiral_ui_shape_rim(cairo_t *cr, enum spiral_cell_shape shape,
                         double x, double y, double w, double h, double r,
                         struct spiral_ui_rgb color, double alpha, double stroke);
void spiral_ui_box(cairo_t *cr, double x, double y, double w, double h, double r,
                   struct spiral_ui_rgb color, double alpha);
void spiral_ui_rim(cairo_t *cr, double x, double y, double w, double h, double r,
                   struct spiral_ui_rgb color, double alpha, double stroke);
void spiral_ui_label(cairo_t *cr, const struct spiral_config *cfg, const char *text,
                     double x, double cy, double width, double size, PangoWeight weight,
                     PangoAlignment align, PangoEllipsizeMode ellipsize,
                     struct spiral_ui_rgb color, double alpha);

/* Crisp vector icon renderer (zero emoji/font dependencies, strict path hygiene). */
void spiral_ui_draw_icon(cairo_t *cr, enum spiral_ds_icon icon,
                         double cx, double cy, double s,
                         struct spiral_ui_rgb col, double alpha);

/* Signature contour-filled accent core (always rank 0). */
void spiral_ui_draw_core(cairo_t *cr, double side, struct spiral_ui_rgb accent);
void spiral_ui_draw_core_alpha(cairo_t *cr, double side, struct spiral_ui_rgb accent, double alpha);

/* Fast 3-pass separable Gaussian-like box blur on premultiplied ARGB32 pixels. */
void spiral_ui_blur_argb32(unsigned char *data, int width, int height, int stride, int radius);

/* Release cached decoded/blurred wallpaper surfaces. */
void spiral_ui_clear_wallpaper_cache(void);

/* Center-cell Search / Prompt / Inline Editor card. */
void spiral_ui_draw_center_input(cairo_t *cr, const struct spiral_config *cfg,
                                 const struct spiral_center_spec *input,
                                 double side, double pad,
                                 struct spiral_ui_rgb ink, struct spiral_ui_rgb warn);

/* Draw a battery indicator inline (used by System tile on Home spiral). */
void spiral_ui_draw_battery(cairo_t *cr, double x, double cy, double size,
                            int battery_pct, struct spiral_ui_rgb ink);

/* Draw a single Spiral tile at layout->rects[rank].
 * tile_backdrop is an optional full-screen blurred wallpaper surface for frosted glass. */
void spiral_ui_draw_tile_backdrop(cairo_t *cr, const struct spiral_config *cfg,
                                  const struct spiral_layout *layout,
                                  int rank, const struct spiral_tile_spec *tile,
                                  bool active, bool active_is_keyboard,
                                  const struct spiral_center_spec *center_input,
                                  cairo_surface_t *tile_backdrop);
void spiral_ui_draw_tile(cairo_t *cr, const struct spiral_config *cfg,
                         const struct spiral_layout *layout,
                         int rank, const struct spiral_tile_spec *tile,
                         bool active, bool active_is_keyboard,
                         const struct spiral_center_spec *center_input);

/* Render a complete Spiral screen onto a Cairo context. */
void spiral_ui_render_screen(cairo_t *cr, const struct spiral_config *cfg,
                             const struct spiral_layout *layout,
                             const struct spiral_screen_spec *screen);

#endif /* SPIRAL_UI_H */
