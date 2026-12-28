#include "spiral_render.h"
#include "spiral_apps.h"
#include "spiral_ui.h"

#include <drm_fourcc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>

struct spiral_mem_buffer {
    struct wlr_buffer base;
    void *data;
    size_t stride;
    uint32_t format;
    int logical_w, logical_h;
};

static void mem_buf_destroy(struct wlr_buffer *wlr_buf) {
    struct spiral_mem_buffer *buf = wl_container_of(wlr_buf, buf, base);
    free(buf->data);
    free(buf);
}

static bool mem_buf_begin_data_ptr_access(struct wlr_buffer *wlr_buf, uint32_t flags,
                                          void **data, uint32_t *format, size_t *stride) {
    (void)flags;
    struct spiral_mem_buffer *buf = wl_container_of(wlr_buf, buf, base);
    *data = buf->data;
    *format = buf->format;
    *stride = buf->stride;
    return true;
}

static void mem_buf_end_data_ptr_access(struct wlr_buffer *wlr_buf) {
    (void)wlr_buf;
}

static const struct wlr_buffer_impl mem_buf_impl = {
    .destroy = mem_buf_destroy,
    .begin_data_ptr_access = mem_buf_begin_data_ptr_access,
    .end_data_ptr_access = mem_buf_end_data_ptr_access,
};

static double render_scale = 1.0;

void spiral_render_set_scale(double scale) {
    render_scale = scale > 0.0 ? scale : 1.0;
}

/* width/height are logical; the buffer holds render_scale times as many pixels. */
static struct spiral_mem_buffer *create_mem_buffer(int width, int height) {
    if (width <= 0 || height <= 0) return NULL;
    int logical_w = width, logical_h = height;
    width = (int)lround(width * render_scale);
    height = (int)lround(height * render_scale);
    struct spiral_mem_buffer *buf = calloc(1, sizeof(*buf));
    if (!buf) return NULL;

    size_t stride = (size_t)width * 4;
    buf->data = calloc((size_t)height, stride);
    if (!buf->data) {
        free(buf);
        return NULL;
    }
    buf->stride = stride;
    buf->format = DRM_FORMAT_ARGB8888;
    buf->logical_w = logical_w;
    buf->logical_h = logical_h;
    wlr_buffer_init(&buf->base, &mem_buf_impl, width, height);
    return buf;
}

static double clamp01(double v) {
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

static void resolve_home_icon_cached(const char *icon_name, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!icon_name || !icon_name[0]) return;

    static struct {
        bool used;
        char name[SPIRAL_STR_SMALL];
        char path[SPIRAL_STR_LONG];
    } cache[32];
    static size_t next_slot = 0;

    for (size_t i = 0; i < sizeof(cache) / sizeof(cache[0]); i++) {
        if (cache[i].used && strcmp(cache[i].name, icon_name) == 0) {
            snprintf(out, cap, "%s", cache[i].path);
            return;
        }
    }
    char resolved[SPIRAL_STR_LONG];
    resolved[0] = '\0';
    spiral_resolve_app_icon(icon_name, resolved, sizeof(resolved));

    cache[next_slot].used = true;
    snprintf(cache[next_slot].name, sizeof(cache[next_slot].name), "%s", icon_name);
    snprintf(cache[next_slot].path, sizeof(cache[next_slot].path), "%s", resolved);
    next_slot = (next_slot + 1) % (sizeof(cache) / sizeof(cache[0]));
    snprintf(out, cap, "%s", resolved);
}

static void draw_system_overlay(cairo_t *cr, const struct spiral_render_state *st, int rank,
                                int widget_idx) {
    const struct spiral_config *cfg = st->cfg;
    const struct spiral_theme *theme = &cfg->theme;
    const struct spiral_rect *rc = &st->layout->rects[rank];
    const struct spiral_sys_metrics *sys = &st->widgets->sys;
    const struct spiral_widget_def *w = &cfg->widgets[widget_idx];
    const struct spiral_widget_snapshot *snap = &st->widgets->data[widget_idx];
    double side = rc->w;
    bool compact = side < SPIRAL_DS_COMPACT_PX;
    bool meters = (side >= 164.0);
    if (compact && !meters) return;

    double pad = round(side * SPIRAL_DS_PAD_RATIO);
    double width = side - 2 * pad;
    double sub_size = fmin(17.5, fmax(10.5, side * 0.068));
    bool core = (rank == 0);
    struct spiral_ui_rgb accent = spiral_ui_hex_rgb(theme->accent_hex);
    struct spiral_ui_rgb ink = core ? spiral_ui_contrast_ink(accent) : spiral_ui_hex_rgb(theme->text_hex);
    struct spiral_ui_rgb icon = core ? ink : (snap->is_alert ? spiral_ui_hex_rgb(theme->warn_hex) : spiral_ui_hex_rgb(w->accent_hex));

    cairo_save(cr);
    cairo_translate(cr, rc->x, rc->y);
    if (sys->battery_pct >= 0 && !compact) {
        spiral_ui_draw_battery(cr, pad, side * 0.44, sub_size, sys->battery_pct, icon);
        double inset = sub_size * 1.45 + 9;
        spiral_ui_label(cr, cfg, snap->badge, pad + inset, side * 0.44, width - inset, sub_size,
                        PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, icon, 1.0);
    }
    if (meters) {
        double msize = fmin(sub_size, side * 0.065);
        double mw = (side - 2 * pad - 12) / 2.0;
        for (int i = 0; i < 2; i++) {
            double x = pad + i * (mw + 12);
            double value = i ? sys->mem_pct : sys->cpu_pct;
            char percent[24];
            snprintf(percent, sizeof(percent), "%s %.0f%%", i ? "RAM" : "CPU", value);
            spiral_ui_label(cr, cfg, percent, x, side - pad - msize - 4, mw, msize,
                            PANGO_WEIGHT_MEDIUM, PANGO_ALIGN_LEFT, PANGO_ELLIPSIZE_END, ink, 0.86);
            spiral_ui_box(cr, x, side - pad - 4, mw, 4, 2, ink, 0.13);
            spiral_ui_box(cr, x, side - pad - 4, mw * clamp01(value / 100.0), 4, 2, icon, 1.0);
        }
    }
    cairo_restore(cr);
}

/* A cairo context that draws in logical coordinates onto the scaled buffer. */
static cairo_surface_t *surface_for(struct spiral_mem_buffer *buf) {
    cairo_surface_t *surf = cairo_image_surface_create_for_data(
        buf->data, CAIRO_FORMAT_ARGB32, buf->base.width, buf->base.height, (int)buf->stride);
    cairo_surface_set_device_scale(surf, buf->base.width / (double)buf->logical_w,
                                   buf->base.height / (double)buf->logical_h);
    return surf;
}

struct wlr_buffer *spiral_render_screen_buffer(int width, int height,
                                               const struct spiral_config *cfg,
                                               const struct spiral_layout *layout,
                                               const struct spiral_screen_spec *screen) {
    struct spiral_mem_buffer *buf = create_mem_buffer(width, height);
    if (!buf) return NULL;
    cairo_surface_t *surf = surface_for(buf);
    cairo_t *cr = cairo_create(surf);
    spiral_ui_render_screen(cr, cfg, layout, screen);
    cairo_surface_flush(surf);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return &buf->base;
}

struct wlr_buffer *spiral_render_home(const struct spiral_render_state *st) {
    int W = st->layout->output_w, H = st->layout->output_h;
    struct spiral_mem_buffer *buf = create_mem_buffer(W, H);
    if (!buf) return NULL;
    cairo_surface_t *surf = surface_for(buf);
    cairo_t *cr = cairo_create(surf);

    struct spiral_screen_spec screen;
    memset(&screen, 0, sizeof(screen));
    screen.selected_rank = st->active_rank;
    screen.active_is_keyboard = st->active_is_keyboard;

    int count = st->learner->ranked_count;
    if (count > st->layout->cell_count) count = st->layout->cell_count;
    if (count > SPIRAL_MAX_CELLS) count = SPIRAL_MAX_CELLS;
    screen.tile_count = count;

    for (int rank = 0; rank < count; rank++) {
        int idx = st->learner->ordered_indices[rank];
        const struct spiral_widget_def *w = &st->cfg->widgets[idx];
        const struct spiral_widget_snapshot *snap = &st->widgets->data[idx];
        struct spiral_tile_spec *t = &screen.tiles[rank];
        t->icon = spiral_ds_icon_for_widget(w->kind);
        if (w->icon_name[0]) {
            resolve_home_icon_cached(w->icon_name, t->icon_path, sizeof(t->icon_path));
        }
        snprintf(t->title, sizeof(t->title), "%s", w->title);
        snprintf(t->subline, sizeof(t->subline), "%s", snap->subline);
        snprintf(t->accent_hex, sizeof(t->accent_hex), "%s", w->accent_hex);
        t->meter = -1.0;
        t->pinned = st->learner->stats[idx].pinned;
        t->has_dot = st->running_flags[idx];
        t->dot_ok = true;
        t->is_alert = snap->is_alert;

        bool compact = (st->layout->rects[rank].w < SPIRAL_DS_COMPACT_PX);
        enum spiral_cell_shape sh = st->cfg->theme.cell_shape;
        bool sq_like = (sh == CELL_SHAPE_ROUNDED || sh == CELL_SHAPE_SQUARE ||
                        sh == CELL_SHAPE_SQUIRCLE || sh == CELL_SHAPE_OCTAGON);
        bool meters = (w->kind == WIDGET_SYSTEM && sq_like && st->layout->rects[rank].w >= 164.0);
        switch (w->kind) {
        case WIDGET_CLOCK:
            snprintf(t->title, sizeof(t->title), "%.63s", snap->headline);
            t->title_scale = 0.20;
            if (compact) snprintf(t->subline, sizeof(t->subline), "%s", snap->detail[1]);
            break;
        case WIDGET_SYSTEM:
            if (meters) t->subline[0] = '\0';
            else snprintf(t->subline, sizeof(t->subline), "%s", snap->headline);
            break;
        case WIDGET_TERMINAL:
        case WIDGET_WEB:
            snprintf(t->subline, sizeof(t->subline), "%s", snap->headline);
            break;
        case WIDGET_MEDIA:
            if (st->widgets->sys.media_title[0]) snprintf(t->subline, sizeof(t->subline), "%s", snap->headline);
            break;
        case WIDGET_FILES:
            if (compact) snprintf(t->subline, sizeof(t->subline), "%s", snap->headline);
            break;
        case WIDGET_AI:
            if (st->llm_busy) snprintf(t->subline, sizeof(t->subline), "Syncing…");
            break;
        default:
            break;
        }
    }

    if (st->prompt_text) {
        screen.has_center_input = true;
        screen.center_input.icon = DS_ICON_AI;
        snprintf(screen.center_input.heading, sizeof(screen.center_input.heading), "AI Prompt");
        screen.center_input.text = st->prompt_text;
        screen.center_input.placeholder = "Ask or prioritize…";
        snprintf(screen.center_input.hint, sizeof(screen.center_input.hint), "Enter apply · Esc cancel");
    } else if (st->prompt_feedback) {
        screen.has_center_input = true;
        screen.center_input.icon = DS_ICON_AI;
        screen.center_input.read_only = true;
        snprintf(screen.center_input.heading, sizeof(screen.center_input.heading), "Spiral AI");
        screen.center_input.text = st->prompt_feedback;
    }

    spiral_ui_render_screen(cr, st->cfg, st->layout, &screen);

    /* Render System tile live battery & dual CPU/RAM meters on top of square-like tiles. */
    enum spiral_cell_shape sh = st->cfg->theme.cell_shape;
    bool sq_like = (sh == CELL_SHAPE_ROUNDED || sh == CELL_SHAPE_SQUARE ||
                    sh == CELL_SHAPE_SQUIRCLE || sh == CELL_SHAPE_OCTAGON);
    if (!screen.has_center_input && sq_like) {
        for (int rank = 0; rank < count; rank++) {
            int idx = st->learner->ordered_indices[rank];
            if (st->cfg->widgets[idx].kind == WIDGET_SYSTEM) {
                draw_system_overlay(cr, st, rank, idx);
            }
        }
    }

    cairo_surface_flush(surf);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return &buf->base;
}

void spiral_render_settings_cairo(cairo_t *cr, int W, int H,
                                  const struct spiral_config *cfg,
                                  struct spiral_settings *st) {
    if (!cr || !cfg || !st || W <= 0 || H <= 0) return;
    spiral_settings_compute_layout(st, cfg, W, H);
    struct spiral_screen_spec screen;
    spiral_settings_build_screen(st, cfg, &screen);
    spiral_ui_render_screen(cr, cfg, &st->layout, &screen);
}

struct wlr_buffer *spiral_render_settings(int width, int height,
                                          const struct spiral_config *cfg,
                                          struct spiral_settings *settings) {
    spiral_settings_compute_layout(settings, cfg, width, height);
    struct spiral_screen_spec screen;
    spiral_settings_build_screen(settings, cfg, &screen);
    return spiral_render_screen_buffer(width, height, cfg, &settings->layout, &screen);
}

struct wlr_buffer *spiral_render_toast(int side, const struct spiral_config *cfg,
                                       const struct spiral_tile_spec *tile) {
    struct spiral_mem_buffer *buf = create_mem_buffer(side, side);
    if (!buf) return NULL;
    cairo_surface_t *surf = surface_for(buf);
    cairo_t *cr = cairo_create(surf);
    /* One ordinary outer tile (rank 1) on a transparent canvas. */
    struct spiral_layout layout = {0};
    layout.output_w = layout.output_h = side;
    layout.cell_count = 2;
    layout.rects[1] = (struct spiral_rect){0, 0, side, side};
    struct spiral_config opaque = *cfg;
    opaque.theme.opacity = 0.98;
    opaque.show_numbers = false;
    spiral_ui_draw_tile(cr, &opaque, &layout, 1, tile, false, false, NULL);
    cairo_surface_flush(surf);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return &buf->base;
}
