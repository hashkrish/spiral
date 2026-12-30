#include "spiral_ui.h"
#include "spiral_apps.h"

#include "spiral_media.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double clamp01(double v) {
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

static void set_rgb(cairo_t *cr, struct spiral_ui_rgb c, double alpha) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, alpha);
}

struct spiral_ui_rgb spiral_ui_lerp_rgb(struct spiral_ui_rgb a, struct spiral_ui_rgb b, double t) {
    t = clamp01(t);
    struct spiral_ui_rgb out = {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
    };
    return out;
}

struct spiral_ui_rgb spiral_ui_hex_rgb(const char *hex) {
    struct spiral_ui_rgb c = { 0.5, 0.5, 0.5 };
    double a = 1.0;
    spiral_hex_to_rgba(hex, &c.r, &c.g, &c.b, &a);
    return c;
}

struct spiral_ui_rgb spiral_ui_contrast_ink(struct spiral_ui_rgb bg) {
    double brightness = bg.r * 0.299 + bg.g * 0.587 + bg.b * 0.114;
    return spiral_ui_hex_rgb(brightness > SPIRAL_DS_BRIGHTNESS_CUTOFF ? "#101b1c" : "#ffffff");
}

void spiral_ui_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r < 0) r = 0;
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

void spiral_ui_shape_path(cairo_t *cr, enum spiral_cell_shape shape,
                          double x, double y, double w, double h, double r) {
    if (w <= 0 || h <= 0) return;
    cairo_new_sub_path(cr);
    switch (shape) {
    case CELL_SHAPE_SQUARE:
        cairo_rectangle(cr, x, y, w, h);
        return;
    case CELL_SHAPE_SQUIRCLE: {
        /* Smooth superellipse (|x|^n + |y|^n = 1, n = 4) */
        double cx = x + w * 0.5, cy = y + h * 0.5;
        double rx = w * 0.5, ry = h * 0.5;
        const int segs = 64;
        for (int i = 0; i < segs; i++) {
            double t = (2.0 * M_PI * (double)i) / (double)segs;
            double ct = cos(t), st = sin(t);
            double px = cx + rx * (ct < 0 ? -1.0 : 1.0) * pow(fabs(ct), 0.5);
            double py = cy + ry * (st < 0 ? -1.0 : 1.0) * pow(fabs(st), 0.5);
            if (i == 0) cairo_move_to(cr, px, py);
            else cairo_line_to(cr, px, py);
        }
        cairo_close_path(cr);
        return;
    }
    case CELL_SHAPE_CIRCLE:
        cairo_arc(cr, x + w * 0.5, y + h * 0.5, fmin(w, h) * 0.5, 0, 2 * M_PI);
        cairo_close_path(cr);
        return;
    case CELL_SHAPE_DIAMOND:
        cairo_move_to(cr, x + w * 0.5, y);
        cairo_line_to(cr, x + w, y + h * 0.5);
        cairo_line_to(cr, x + w * 0.5, y + h);
        cairo_line_to(cr, x, y + h * 0.5);
        cairo_close_path(cr);
        return;
    case CELL_SHAPE_HEXAGON:
        cairo_move_to(cr, x + w * 0.25, y + h * 0.06);
        cairo_line_to(cr, x + w * 0.75, y + h * 0.06);
        cairo_line_to(cr, x + w, y + h * 0.5);
        cairo_line_to(cr, x + w * 0.75, y + h * 0.94);
        cairo_line_to(cr, x + w * 0.25, y + h * 0.94);
        cairo_line_to(cr, x, y + h * 0.5);
        cairo_close_path(cr);
        return;
    case CELL_SHAPE_OCTAGON: {
        double c = fmin(w, h) * 0.22;
        cairo_move_to(cr, x + c, y);
        cairo_line_to(cr, x + w - c, y);
        cairo_line_to(cr, x + w, y + c);
        cairo_line_to(cr, x + w, y + h - c);
        cairo_line_to(cr, x + w - c, y + h);
        cairo_line_to(cr, x + c, y + h);
        cairo_line_to(cr, x, y + h - c);
        cairo_line_to(cr, x, y + c);
        cairo_close_path(cr);
        return;
    }
    case CELL_SHAPE_ROUNDED:
    default:
        spiral_ui_rounded_rect(cr, x, y, w, h, r);
        return;
    }
}

void spiral_ui_shape_rim(cairo_t *cr, enum spiral_cell_shape shape,
                         double x, double y, double w, double h, double r,
                         struct spiral_ui_rgb color, double alpha, double stroke) {
    if (w <= stroke || h <= stroke) return;
    double d = stroke / 2.0;
    cairo_new_path(cr);
    spiral_ui_shape_path(cr, shape, x + d, y + d, w - stroke, h - stroke, r - d);
    set_rgb(cr, color, alpha);
    cairo_set_line_width(cr, stroke);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke(cr);
}

void spiral_ui_box(cairo_t *cr, double x, double y, double w, double h, double r,
                   struct spiral_ui_rgb color, double alpha) {
    if (w <= 0 || h <= 0) return;
    spiral_ui_rounded_rect(cr, x, y, w, h, r);
    set_rgb(cr, color, alpha);
    cairo_fill(cr);
}

void spiral_ui_rim(cairo_t *cr, double x, double y, double w, double h, double r,
                   struct spiral_ui_rgb color, double alpha, double stroke) {
    if (w <= stroke || h <= stroke) return;
    double d = stroke / 2.0;
    spiral_ui_rounded_rect(cr, x + d, y + d, w - stroke, h - stroke, r - d);
    set_rgb(cr, color, alpha);
    cairo_set_line_width(cr, stroke);
    cairo_stroke(cr);
}

void spiral_ui_label(cairo_t *cr, const struct spiral_config *cfg, const char *text,
                     double x, double cy, double width, double size, PangoWeight weight,
                     PangoAlignment align, PangoEllipsizeMode ellipsize,
                     struct spiral_ui_rgb color, double alpha) {
    if (!text || !*text || width < 5) return;
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, cfg->font_family);
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_font_description_set_weight(font, weight);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
    pango_layout_set_alignment(layout, align);
    pango_layout_set_ellipsize(layout, ellipsize);
    char *valid = g_utf8_make_valid(text, -1);
    pango_layout_set_text(layout, valid, -1);
    g_free(valid);
    int height = 0;
    pango_layout_get_pixel_size(layout, NULL, &height);
    cairo_move_to(cr, round(x), round(cy - height / 2.0));
    set_rgb(cr, color, alpha);
    pango_cairo_show_layout(cr, layout);
    cairo_new_path(cr); /* Prevent stray path joins from Pango's current point. */
    g_object_unref(layout);
}

/* Whole text over several lines in a box, shrinking the font to fit. */
static void draw_wrapped_title(cairo_t *cr, const struct spiral_config *cfg, const char *text,
                               double x, double y, double width, double height, double size,
                               PangoAlignment align, struct spiral_ui_rgb color) {
    if (!text || !*text || width < 5 || height < 8) return;
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, cfg->font_family);
    pango_font_description_set_weight(font, PANGO_WEIGHT_SEMIBOLD);
    pango_layout_set_width(layout, (int)(width * PANGO_SCALE));
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_alignment(layout, align);
    char *valid = g_utf8_make_valid(text, -1);
    pango_layout_set_text(layout, valid, -1);
    g_free(valid);
    int h = 0;
    for (;; size -= 1.0) {
        pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
        pango_layout_set_font_description(layout, font);
        pango_layout_get_pixel_size(layout, NULL, &h);
        if (h <= height || size <= 10.0) break;
    }
    if (h > height) {
        pango_layout_set_height(layout, (int)(height * PANGO_SCALE));
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        pango_layout_get_pixel_size(layout, NULL, &h);
    }
    pango_font_description_free(font);
    cairo_move_to(cr, round(x), round(y + fmax(0.0, height - h)));
    set_rgb(cr, color, 1.0);
    pango_cairo_show_layout(cr, layout);
    cairo_new_path(cr);
    g_object_unref(layout);
}

void spiral_ui_draw_icon(cairo_t *cr, enum spiral_ds_icon icon,
                         double cx, double cy, double s,
                         struct spiral_ui_rgb col, double alpha) {
    cairo_save(cr);
    cairo_new_path(cr);
    set_rgb(cr, col, alpha);
    cairo_set_line_width(cr, fmax(1.4, s * 0.079));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double r = s * 0.44;

    switch (icon) {
    case DS_ICON_CLOCK:
        cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, cx, cy);
        cairo_line_to(cr, cx, cy - r * 0.56);
        cairo_move_to(cr, cx, cy);
        cairo_line_to(cr, cx + r * 0.44, cy + r * 0.22);
        cairo_stroke(cr);
        break;
    case DS_ICON_SYSTEM:
        cairo_move_to(cr, cx - r, cy + r * 0.05);
        cairo_line_to(cr, cx - r * 0.42, cy + r * 0.05);
        cairo_line_to(cr, cx - r * 0.16, cy - r * 0.65);
        cairo_line_to(cr, cx + r * 0.18, cy + r * 0.60);
        cairo_line_to(cr, cx + r * 0.44, cy + r * 0.05);
        cairo_line_to(cr, cx + r, cy + r * 0.05);
        cairo_stroke(cr);
        break;
    case DS_ICON_NOTES:
        spiral_ui_rounded_rect(cr, cx - r * 0.78, cy - r * 0.88, r * 1.56, r * 1.76, r * 0.26);
        cairo_stroke(cr);
        cairo_move_to(cr, cx - r * 0.38, cy - r * 0.30);
        cairo_line_to(cr, cx + r * 0.38, cy - r * 0.30);
        cairo_move_to(cr, cx - r * 0.38, cy + r * 0.12);
        cairo_line_to(cr, cx + r * 0.38, cy + r * 0.12);
        cairo_move_to(cr, cx - r * 0.38, cy + r * 0.50);
        cairo_line_to(cr, cx + r * 0.08, cy + r * 0.50);
        cairo_stroke(cr);
        break;
    case DS_ICON_TERMINAL:
        spiral_ui_rounded_rect(cr, cx - r * 1.12, cy - r * 0.89, r * 2.24, r * 1.78, r * 0.25);
        cairo_stroke(cr);
        cairo_move_to(cr, cx - r * 0.62, cy - r * 0.32);
        cairo_line_to(cr, cx - r * 0.14, cy);
        cairo_line_to(cr, cx - r * 0.62, cy + r * 0.32);
        cairo_move_to(cr, cx + r * 0.03, cy + r * 0.32);
        cairo_line_to(cr, cx + r * 0.60, cy + r * 0.32);
        cairo_stroke(cr);
        break;
    case DS_ICON_MEDIA:
    case DS_ICON_PLAY:
        cairo_move_to(cr, cx - r * 0.42, cy - r * 0.68);
        cairo_line_to(cr, cx + r * 0.72, cy);
        cairo_line_to(cr, cx - r * 0.42, cy + r * 0.68);
        cairo_close_path(cr);
        cairo_stroke_preserve(cr);
        set_rgb(cr, col, alpha * 0.25);
        cairo_fill(cr);
        break;
    case DS_ICON_PAUSE:
        spiral_ui_rounded_rect(cr, cx - r * 0.58, cy - r * 0.68, r * 0.38, r * 1.36, r * 0.12);
        cairo_stroke(cr);
        spiral_ui_rounded_rect(cr, cx + r * 0.20, cy - r * 0.68, r * 0.38, r * 1.36, r * 0.12);
        cairo_stroke(cr);
        break;
    case DS_ICON_NEXT:
        cairo_move_to(cr, cx - r * 0.62, cy - r * 0.62);
        cairo_line_to(cr, cx + r * 0.28, cy);
        cairo_line_to(cr, cx - r * 0.62, cy + r * 0.62);
        cairo_close_path(cr);
        cairo_stroke_preserve(cr);
        set_rgb(cr, col, alpha * 0.22);
        cairo_fill(cr);
        set_rgb(cr, col, alpha);
        cairo_move_to(cr, cx + r * 0.56, cy - r * 0.62);
        cairo_line_to(cr, cx + r * 0.56, cy + r * 0.62);
        cairo_stroke(cr);
        break;
    case DS_ICON_PREV:
        cairo_move_to(cr, cx + r * 0.62, cy - r * 0.62);
        cairo_line_to(cr, cx - r * 0.28, cy);
        cairo_line_to(cr, cx + r * 0.62, cy + r * 0.62);
        cairo_close_path(cr);
        cairo_stroke_preserve(cr);
        set_rgb(cr, col, alpha * 0.22);
        cairo_fill(cr);
        set_rgb(cr, col, alpha);
        cairo_move_to(cr, cx - r * 0.56, cy - r * 0.62);
        cairo_line_to(cr, cx - r * 0.56, cy + r * 0.62);
        cairo_stroke(cr);
        break;
    case DS_ICON_VOL_UP:
    case DS_ICON_VOL_DOWN:
    case DS_ICON_MUTE:
        cairo_move_to(cr, cx - r * 0.85, cy - r * 0.32);
        cairo_line_to(cr, cx - r * 0.40, cy - r * 0.32);
        cairo_line_to(cr, cx + r * 0.06, cy - r * 0.68);
        cairo_line_to(cr, cx + r * 0.06, cy + r * 0.68);
        cairo_line_to(cr, cx - r * 0.40, cy + r * 0.32);
        cairo_line_to(cr, cx - r * 0.85, cy + r * 0.32);
        cairo_close_path(cr);
        cairo_stroke(cr);
        if (icon == DS_ICON_VOL_UP) {
            cairo_move_to(cr, cx + r * 0.38, cy);
            cairo_line_to(cr, cx + r * 0.90, cy);
            cairo_move_to(cr, cx + r * 0.64, cy - r * 0.26);
            cairo_line_to(cr, cx + r * 0.64, cy + r * 0.26);
            cairo_stroke(cr);
        } else if (icon == DS_ICON_VOL_DOWN) {
            cairo_move_to(cr, cx + r * 0.38, cy);
            cairo_line_to(cr, cx + r * 0.90, cy);
            cairo_stroke(cr);
        } else {
            cairo_move_to(cr, cx + r * 0.36, cy - r * 0.28);
            cairo_line_to(cr, cx + r * 0.88, cy + r * 0.28);
            cairo_move_to(cr, cx + r * 0.88, cy - r * 0.28);
            cairo_line_to(cr, cx + r * 0.36, cy + r * 0.28);
            cairo_stroke(cr);
        }
        break;
    case DS_ICON_WEB:
        cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, cx - r, cy);
        cairo_line_to(cr, cx + r, cy);
        cairo_stroke(cr);
        cairo_save(cr);
        cairo_translate(cr, cx, cy);
        cairo_scale(cr, 0.52, 1.0);
        cairo_new_path(cr);
        cairo_arc(cr, 0, 0, r, 0, 2 * M_PI);
        cairo_restore(cr);
        cairo_stroke(cr);
        break;
    case DS_ICON_NETWORK:
        cairo_arc(cr, cx, cy + r * 0.65, r * 1.48, -M_PI * 0.75, -M_PI * 0.25);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy + r * 0.65, r * 0.15, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy + r * 0.65, r * 0.56, -M_PI * 0.78, -M_PI * 0.22);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy + r * 0.65, r * 1.00, -M_PI * 0.78, -M_PI * 0.22);
        cairo_stroke(cr);
        break;
    case DS_ICON_FILES:
        cairo_move_to(cr, cx - r * 0.88, cy - r * 0.52);
        cairo_line_to(cr, cx - r * 0.22, cy - r * 0.52);
        cairo_line_to(cr, cx, cy - r * 0.24);
        cairo_line_to(cr, cx + r * 0.88, cy - r * 0.24);
        cairo_line_to(cr, cx + r * 0.88, cy + r * 0.62);
        cairo_line_to(cr, cx - r * 0.88, cy + r * 0.62);
        cairo_close_path(cr);
        cairo_stroke(cr);
        break;
    case DS_ICON_FILE:
        cairo_move_to(cr, cx - r * 0.66, cy - r * 0.86);
        cairo_line_to(cr, cx + r * 0.22, cy - r * 0.86);
        cairo_line_to(cr, cx + r * 0.66, cy - r * 0.42);
        cairo_line_to(cr, cx + r * 0.66, cy + r * 0.86);
        cairo_line_to(cr, cx - r * 0.66, cy + r * 0.86);
        cairo_close_path(cr);
        cairo_stroke(cr);
        cairo_move_to(cr, cx + r * 0.22, cy - r * 0.86);
        cairo_line_to(cr, cx + r * 0.22, cy - r * 0.42);
        cairo_line_to(cr, cx + r * 0.66, cy - r * 0.42);
        cairo_stroke(cr);
        break;
    case DS_ICON_LAUNCHER: {
        double b = r * 0.78, g = r * 0.31;
        spiral_ui_rounded_rect(cr, cx - b - g * 0.5, cy - b - g * 0.5, b, b, r * 0.18);
        cairo_stroke(cr);
        spiral_ui_rounded_rect(cr, cx + g * 0.5, cy - b - g * 0.5, b, b, r * 0.18);
        cairo_stroke(cr);
        spiral_ui_rounded_rect(cr, cx - b - g * 0.5, cy + g * 0.5, b, b, r * 0.18);
        cairo_stroke(cr);
        spiral_ui_rounded_rect(cr, cx + g * 0.5, cy + g * 0.5, b, b, r * 0.18);
        cairo_stroke(cr);
        break;
    }
    case DS_ICON_WEATHER:
        cairo_arc(cr, cx, cy - r * 0.05, r * 0.42, 0, 2 * M_PI);
        cairo_stroke(cr);
        for (int k = 0; k < 8; k++) {
            double ang = k * (M_PI / 4.0);
            cairo_move_to(cr, cx + cos(ang) * r * 0.68, cy - r * 0.05 + sin(ang) * r * 0.68);
            cairo_line_to(cr, cx + cos(ang) * r * 0.96, cy - r * 0.05 + sin(ang) * r * 0.96);
        }
        cairo_stroke(cr);
        break;
    case DS_ICON_AI:
        cairo_move_to(cr, cx + 0.75 * r, cy - 1.05 * r);
        cairo_rel_line_to(cr, 0, 0.55 * r);
        cairo_move_to(cr, cx + 0.475 * r, cy - 0.775 * r);
        cairo_rel_line_to(cr, 0.55 * r, 0);
        cairo_stroke(cr);
        cx -= 0.15 * r;
        cy += 0.13 * r;
        r *= 0.9;
        cairo_move_to(cr, cx, cy - r);
        cairo_curve_to(cr, cx + r * 0.14, cy - r * 0.24, cx + r * 0.24, cy - r * 0.14, cx + r, cy);
        cairo_curve_to(cr, cx + r * 0.24, cy + r * 0.14, cx + r * 0.14, cy + r * 0.24, cx, cy + r);
        cairo_curve_to(cr, cx - r * 0.14, cy + r * 0.24, cx - r * 0.24, cy + r * 0.14, cx - r, cy);
        cairo_curve_to(cr, cx - r * 0.24, cy - r * 0.14, cx - r * 0.14, cy - r * 0.24, cx, cy - r);
        cairo_close_path(cr);
        cairo_stroke_preserve(cr);
        set_rgb(cr, col, alpha * 0.28);
        cairo_fill(cr);
        break;
    case DS_ICON_SETTINGS: {
        double ro = r * 0.94, ri = r * 0.68, rc_inner = r * 0.32;
        for (int k = 0; k < 8; k++) {
            double a0 = k * (M_PI / 4.0) - 0.17;
            double a1 = k * (M_PI / 4.0) + 0.17;
            double a2 = a1 + 0.14;
            double a3 = (k + 1) * (M_PI / 4.0) - 0.17 - 0.14;
            if (k == 0) cairo_move_to(cr, cx + cos(a0) * ro, cy + sin(a0) * ro);
            else cairo_line_to(cr, cx + cos(a0) * ro, cy + sin(a0) * ro);
            cairo_line_to(cr, cx + cos(a1) * ro, cy + sin(a1) * ro);
            cairo_line_to(cr, cx + cos(a2) * ri, cy + sin(a2) * ri);
            cairo_line_to(cr, cx + cos(a3) * ri, cy + sin(a3) * ri);
        }
        cairo_close_path(cr);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, rc_inner, 0, 2 * M_PI);
        cairo_stroke(cr);
        break;
    }
    case DS_ICON_SEARCH:
        cairo_arc(cr, cx - r * 0.14, cy - r * 0.14, r * 0.62, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, cx + r * 0.30, cy + r * 0.30);
        cairo_line_to(cr, cx + r * 0.85, cy + r * 0.85);
        cairo_stroke(cr);
        break;
    case DS_ICON_PLUS:
        cairo_move_to(cr, cx - r * 0.72, cy);
        cairo_line_to(cr, cx + r * 0.72, cy);
        cairo_move_to(cr, cx, cy - r * 0.72);
        cairo_line_to(cr, cx, cy + r * 0.72);
        cairo_stroke(cr);
        break;
    case DS_ICON_CHECK:
        cairo_move_to(cr, cx - r * 0.72, cy + r * 0.04);
        cairo_line_to(cr, cx - r * 0.18, cy + r * 0.56);
        cairo_line_to(cr, cx + r * 0.78, cy - r * 0.52);
        cairo_stroke(cr);
        break;
    case DS_ICON_BACK:
        cairo_move_to(cr, cx + r * 0.75, cy);
        cairo_line_to(cr, cx - r * 0.65, cy);
        cairo_move_to(cr, cx - r * 0.12, cy - r * 0.56);
        cairo_line_to(cr, cx - r * 0.68, cy);
        cairo_line_to(cr, cx - r * 0.12, cy + r * 0.56);
        cairo_stroke(cr);
        break;
    case DS_ICON_BELL:
        cairo_new_path(cr);
        cairo_move_to(cr, cx - s * 0.36, cy + s * 0.22);
        cairo_curve_to(cr, cx - s * 0.20, cy + s * 0.06, cx - s * 0.30, cy - s * 0.38, cx, cy - s * 0.38);
        cairo_curve_to(cr, cx + s * 0.30, cy - s * 0.38, cx + s * 0.20, cy + s * 0.06, cx + s * 0.36, cy + s * 0.22);
        cairo_close_path(cr);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy + s * 0.30, s * 0.10, 0, M_PI);
        cairo_stroke(cr);
        break;
    case DS_ICON_SUSPEND: /* crescent */
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, s * 0.40, M_PI * 0.10, M_PI * 1.40);
        cairo_curve_to(cr, cx - s * 0.20, cy + s * 0.05, cx + s * 0.02, cy + s * 0.26,
                       cx + s * 0.40 * cos(M_PI * 0.10), cy + s * 0.40 * sin(M_PI * 0.10));
        cairo_stroke(cr);
        break;
    case DS_ICON_POWER:
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy + s * 0.04, s * 0.38, -M_PI * 0.30, M_PI * 1.30);
        cairo_stroke(cr);
        cairo_move_to(cr, cx, cy - s * 0.46);
        cairo_line_to(cr, cx, cy - s * 0.02);
        cairo_stroke(cr);
        break;
    case DS_ICON_LOCK:
        cairo_new_path(cr);
        cairo_rectangle(cr, cx - s * 0.30, cy - s * 0.04, s * 0.60, s * 0.44);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy - s * 0.18, s * 0.18, M_PI, 2 * M_PI);
        cairo_line_to(cr, cx + s * 0.18, cy - s * 0.04);
        cairo_move_to(cr, cx - s * 0.18, cy - s * 0.18);
        cairo_line_to(cr, cx - s * 0.18, cy - s * 0.04);
        cairo_stroke(cr);
        break;
    case DS_ICON_MOUSE:
        cairo_new_path(cr);
        spiral_ui_rounded_rect(cr, cx - r * 0.56, cy - r * 0.86, r * 1.12, r * 1.72, r * 0.56);
        cairo_stroke(cr);
        cairo_move_to(cr, cx, cy - r * 0.52);
        cairo_line_to(cr, cx, cy - r * 0.14);
        cairo_stroke(cr);
        break;
    case DS_ICON_UP_DIR:
        cairo_move_to(cr, cx, cy + r * 0.72);
        cairo_line_to(cr, cx, cy - r * 0.64);
        cairo_move_to(cr, cx - r * 0.54, cy - r * 0.12);
        cairo_line_to(cr, cx, cy - r * 0.66);
        cairo_line_to(cr, cx + r * 0.54, cy - r * 0.12);
        cairo_stroke(cr);
        break;
    case DS_ICON_REFRESH:
        cairo_arc(cr, cx, cy, r * 0.74, -M_PI * 0.18, M_PI * 1.48);
        cairo_stroke(cr);
        {
            double ax = cx + cos(-M_PI * 0.52) * r * 0.74;
            double ay = cy + sin(-M_PI * 0.52) * r * 0.74;
            cairo_move_to(cr, ax - r * 0.34, ay - r * 0.18);
            cairo_line_to(cr, ax + r * 0.08, ay - r * 0.02);
            cairo_line_to(cr, ax - r * 0.06, ay + r * 0.36);
            cairo_stroke(cr);
        }
        break;
    case DS_ICON_RESIZE:
        spiral_ui_rounded_rect(cr, cx - r * 0.85, cy - r * 0.85, r * 1.70, r * 1.70, r * 0.28);
        cairo_stroke(cr);
        cairo_move_to(cr, cx - r * 0.42, cy + r * 0.42);
        cairo_line_to(cr, cx + r * 0.42, cy - r * 0.42);
        cairo_move_to(cr, cx + r * 0.06, cy - r * 0.42);
        cairo_line_to(cr, cx + r * 0.42, cy - r * 0.42);
        cairo_line_to(cr, cx + r * 0.42, cy - r * 0.06);
        cairo_move_to(cr, cx - r * 0.06, cy + r * 0.42);
        cairo_line_to(cr, cx - r * 0.42, cy + r * 0.42);
        cairo_line_to(cr, cx - r * 0.42, cy + r * 0.06);
        cairo_stroke(cr);
        break;
    case DS_ICON_PALETTE:
        cairo_arc(cr, cx, cy, r * 0.88, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx - r * 0.28, cy - r * 0.20, r * 0.15, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx + r * 0.26, cy - r * 0.20, r * 0.15, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy + r * 0.30, r * 0.15, 0, 2 * M_PI);
        cairo_fill(cr);
        break;
    case DS_ICON_CLOSE:
        cairo_move_to(cr, cx - r * 0.65, cy - r * 0.65);
        cairo_line_to(cr, cx + r * 0.65, cy + r * 0.65);
        cairo_move_to(cr, cx + r * 0.65, cy - r * 0.65);
        cairo_line_to(cr, cx - r * 0.65, cy + r * 0.65);
        cairo_stroke(cr);
        break;
    case DS_ICON_CUSTOM:
    default:
        cairo_move_to(cr, cx, cy - r * 0.85);
        cairo_line_to(cr, cx + r * 0.85, cy);
        cairo_line_to(cr, cx, cy + r * 0.85);
        cairo_line_to(cr, cx - r * 0.85, cy);
        cairo_close_path(cr);
        cairo_stroke(cr);
        break;
    }

    cairo_restore(cr);
}

void spiral_ui_draw_core_alpha(cairo_t *cr, double side, struct spiral_ui_rgb accent, double alpha) {
    set_rgb(cr, accent, clamp01(alpha));
    cairo_paint(cr);
    cairo_save(cr);
    cairo_scale(cr, side, side);
    cairo_set_line_width(cr, 0.005);
    for (int i = 0; i < 30; i++) {
        double t = i / 29.0;
        cairo_move_to(cr, 0.36 + t * 0.62, -0.02);
        cairo_curve_to(cr, 0.90 + t * 0.42, 0.42, 0.34 + t * 0.62, 0.44, 1.02, 0.92 - t * 0.62);
    }
    cairo_set_source_rgba(cr, 0, 0.19, 0.19, 0.125 * clamp01(alpha));
    cairo_stroke(cr);
    cairo_restore(cr);
}

void spiral_ui_draw_core(cairo_t *cr, double side, struct spiral_ui_rgb accent) {
    spiral_ui_draw_core_alpha(cr, side, accent, 1.0);
}

static void box_blur_h(const uint32_t *src, uint32_t *dst, int w, int h, int radius) {
    int div = radius * 2 + 1;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = src + (size_t)y * (size_t)w;
        uint32_t *out = dst + (size_t)y * (size_t)w;
        uint32_t sa = 0, sr = 0, sg = 0, sb = 0;
        for (int k = -radius; k <= radius; k++) {
            int ix = k < 0 ? 0 : (k >= w ? w - 1 : k);
            uint32_t px = row[ix];
            sa += (px >> 24) & 0xffu;
            sr += (px >> 16) & 0xffu;
            sg += (px >> 8) & 0xffu;
            sb += px & 0xffu;
        }
        for (int x = 0; x < w; x++) {
            out[x] = ((sa / (uint32_t)div) << 24) |
                     ((sr / (uint32_t)div) << 16) |
                     ((sg / (uint32_t)div) << 8) |
                     (sb / (uint32_t)div);
            int l = x - radius;
            int r = x + radius + 1;
            uint32_t p_out = row[l < 0 ? 0 : l];
            uint32_t p_in = row[r >= w ? w - 1 : r];
            sa += ((p_in >> 24) & 0xffu) - ((p_out >> 24) & 0xffu);
            sr += ((p_in >> 16) & 0xffu) - ((p_out >> 16) & 0xffu);
            sg += ((p_in >> 8) & 0xffu) - ((p_out >> 8) & 0xffu);
            sb += (p_in & 0xffu) - (p_out & 0xffu);
        }
    }
}

static void box_blur_v(const uint32_t *src, uint32_t *dst, int w, int h, int radius) {
    int div = radius * 2 + 1;
    for (int x = 0; x < w; x++) {
        uint32_t sa = 0, sr = 0, sg = 0, sb = 0;
        for (int k = -radius; k <= radius; k++) {
            int iy = k < 0 ? 0 : (k >= h ? h - 1 : k);
            uint32_t px = src[(size_t)iy * (size_t)w + (size_t)x];
            sa += (px >> 24) & 0xffu;
            sr += (px >> 16) & 0xffu;
            sg += (px >> 8) & 0xffu;
            sb += px & 0xffu;
        }
        for (int y = 0; y < h; y++) {
            dst[(size_t)y * (size_t)w + (size_t)x] =
                ((sa / (uint32_t)div) << 24) |
                ((sr / (uint32_t)div) << 16) |
                ((sg / (uint32_t)div) << 8) |
                (sb / (uint32_t)div);
            int t = y - radius;
            int b = y + radius + 1;
            uint32_t p_out = src[(size_t)(t < 0 ? 0 : t) * (size_t)w + (size_t)x];
            uint32_t p_in = src[(size_t)(b >= h ? h - 1 : b) * (size_t)w + (size_t)x];
            sa += ((p_in >> 24) & 0xffu) - ((p_out >> 24) & 0xffu);
            sr += ((p_in >> 16) & 0xffu) - ((p_out >> 16) & 0xffu);
            sg += ((p_in >> 8) & 0xffu) - ((p_out >> 8) & 0xffu);
            sb += (p_in & 0xffu) - (p_out & 0xffu);
        }
    }
}

void spiral_ui_blur_argb32(unsigned char *data, int width, int height, int stride, int radius) {
    if (!data || width <= 0 || height <= 0 || radius <= 0) return;
    if (radius > 64) radius = 64;

    size_t count = (size_t)width * (size_t)height;
    uint32_t *buf_a = malloc(count * sizeof(uint32_t));
    uint32_t *buf_b = malloc(count * sizeof(uint32_t));
    if (!buf_a || !buf_b) {
        free(buf_a);
        free(buf_b);
        return;
    }

    for (int y = 0; y < height; y++) {
        memcpy(buf_a + (size_t)y * (size_t)width,
               data + (size_t)y * (size_t)stride,
               (size_t)width * sizeof(uint32_t));
    }

    /* 3-pass separable box blur closely approximates a smooth Gaussian kernel. */
    for (int pass = 0; pass < 3; pass++) {
        box_blur_h(buf_a, buf_b, width, height, radius);
        box_blur_v(buf_b, buf_a, width, height, radius);
    }

    for (int y = 0; y < height; y++) {
        memcpy(data + (size_t)y * (size_t)stride,
               buf_a + (size_t)y * (size_t)width,
               (size_t)width * sizeof(uint32_t));
    }

    free(buf_a);
    free(buf_b);
}

static cairo_surface_t *make_blurred_surface(cairo_surface_t *src, int dst_w, int dst_h, int blur) {
    if (!src || blur <= 0 || dst_w <= 0 || dst_h <= 0) return NULL;
    int ds = (blur >= 16) ? 4 : (blur >= 6 ? 2 : 1);
    int sw = dst_w / ds;
    int sh = dst_h / ds;
    if (sw < 16) sw = dst_w;
    if (sh < 16) sh = dst_h;
    int eff_ds = dst_w / sw;
    if (eff_ds < 1) eff_ds = 1;
    int r_small = (int)llround((double)blur / (double)eff_ds);
    if (r_small < 1) r_small = 1;

    cairo_surface_t *small = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
    cairo_t *scr = cairo_create(small);
    cairo_scale(scr, (double)sw / (double)dst_w, (double)sh / (double)dst_h);
    cairo_set_source_surface(scr, src, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(scr), CAIRO_FILTER_BILINEAR);
    cairo_paint(scr);
    cairo_destroy(scr);
    cairo_surface_flush(small);

    spiral_ui_blur_argb32(cairo_image_surface_get_data(small), sw, sh,
                          cairo_image_surface_get_stride(small), r_small);
    cairo_surface_mark_dirty(small);

    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dst_w, dst_h);
    cairo_t *ocr = cairo_create(out);
    cairo_scale(ocr, (double)dst_w / (double)sw, (double)dst_h / (double)sh);
    cairo_set_source_surface(ocr, small, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(ocr), CAIRO_FILTER_BILINEAR);
    cairo_paint(ocr);
    cairo_destroy(ocr);
    cairo_surface_flush(out);
    cairo_surface_destroy(small);
    return out;
}

static cairo_surface_t *wallpaper, *blurred;
static int wallpaper_blur;

void spiral_ui_clear_wallpaper_cache(void) {
    if (wallpaper) cairo_surface_destroy(wallpaper);
    if (blurred) cairo_surface_destroy(blurred);
    wallpaper = blurred = NULL;
    spiral_media_clear();
}

/* w/h are logical; scale is device pixels per logical pixel, so the image and
 * its blur are produced at the display's physical resolution. */
static bool ensure_wallpaper_cache(const struct spiral_config *cfg, int w, int h, double scale) {
    int pw = (int)lround(w * scale), ph = (int)lround(h * scale);
    cairo_surface_t *image = spiral_media_get(cfg->theme.wallpaper_path, pw, ph, MEDIA_WALLPAPER);
    int blur = cfg->theme.blur;
    if (blur < 0) blur = 0;
    if (blur > 40) blur = 40;
    blur = (int)lround(blur * scale);
    if (wallpaper != image || wallpaper_blur != blur) {
        if (wallpaper) cairo_surface_destroy(wallpaper);
        if (blurred) cairo_surface_destroy(blurred);
        wallpaper = image ? cairo_surface_reference(image) : NULL;
        /* The media cache reuses surfaces, so reset any scale from last time. */
        if (image) cairo_surface_set_device_scale(image, 1.0, 1.0);
        blurred = make_blurred_surface(image, pw, ph, blur);
        wallpaper_blur = blur;
    }
    if (wallpaper) cairo_surface_set_device_scale(wallpaper, pw / (double)w, ph / (double)h);
    if (blurred) cairo_surface_set_device_scale(blurred, pw / (double)w, ph / (double)h);
    return wallpaper != NULL;
}

static cairo_surface_t *get_icon_surface(const char *path, int side) {
    int target = side < 24 ? 24 : side > 96 ? 96 : side;
    return spiral_media_get(path, target, target, MEDIA_ICON);
}

static cairo_surface_t *get_thumb_surface(const char *path, int side) {
    int target = side < 64 ? 64 : side > 256 ? 256 : side;
    return spiral_media_get(path, target, target, MEDIA_THUMB);
}

static void draw_text_preview(cairo_t *cr, const struct spiral_config *cfg,
                              enum spiral_cell_shape shape,
                              const char *text, double side, double pad,
                              double bottom_limit,
                              struct spiral_ui_rgb color, double alpha) {
    if (!text || !text[0] || side < 104.0) return;
    bool is_diamond = (shape == CELL_SHAPE_DIAMOND);
    bool centered = (is_diamond || shape == CELL_SHAPE_CIRCLE || shape == CELL_SHAPE_HEXAGON);
    double x = is_diamond ? (side * 0.24) : pad;
    double w = is_diamond ? (side * 0.52) : (side - 2 * pad);
    double top = is_diamond ? (side * 0.22) : (centered ? (side * 0.16) : pad);
    double h = bottom_limit - top;
    if (w < 24.0 || h < 20.0) return;

    double font_px = fmin(10.5, fmax(8.0, side * 0.056));
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, "Monospace");
    pango_font_description_set_absolute_size(font, font_px * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
    pango_layout_set_height(layout, (int)(h * PANGO_SCALE));
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(layout, centered ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);

    char *valid = g_utf8_make_valid(text, -1);
    pango_layout_set_text(layout, valid, -1);
    g_free(valid);

    cairo_save(cr);
    cairo_rectangle(cr, x, top, w, h);
    cairo_clip(cr);
    cairo_move_to(cr, round(x), round(top));
    set_rgb(cr, color, alpha);
    pango_cairo_show_layout(cr, layout);
    cairo_new_path(cr);
    cairo_restore(cr);
    g_object_unref(layout);
}

static void draw_status_badges(cairo_t *cr, int pinned, bool has_dot, bool dot_ok,
                               double x, double y,
                               struct spiral_ui_rgb ink, struct spiral_ui_rgb ok,
                               struct spiral_ui_rgb warn) {
    cairo_save(cr);
    cairo_translate(cr, x, y);
    if (pinned) {
        cairo_new_path(cr);
        set_rgb(cr, ink, 1.0);
        cairo_set_line_width(cr, 1.6);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        if (pinned == 1) {
            cairo_rotate(cr, 0.65);
            cairo_move_to(cr, -4, -6);
            cairo_line_to(cr, 4, -6);
            cairo_line_to(cr, 3, -1);
            cairo_line_to(cr, 6, 2);
            cairo_line_to(cr, -6, 2);
            cairo_line_to(cr, -3, -1);
            cairo_close_path(cr);
            cairo_fill(cr);
            cairo_move_to(cr, 0, 1);
            cairo_line_to(cr, 0, 7);
        } else {
            cairo_move_to(cr, -5, -2);
            cairo_line_to(cr, 0, 3);
            cairo_line_to(cr, 5, -2);
        }
        cairo_stroke(cr);
    }
    cairo_restore(cr);
    if (has_dot) {
        cairo_new_path(cr);
        set_rgb(cr, dot_ok ? ok : warn, 1.0);
        cairo_arc(cr, x - (pinned ? 17 : 0), y, SPIRAL_DS_DOT_RADIUS, 0, 2 * M_PI);
        cairo_fill(cr);
    }
}

void spiral_ui_draw_battery(cairo_t *cr, double x, double cy, double size,
                            int battery_pct, struct spiral_ui_rgb ink) {
    double width = size * 1.45, height = size * 0.78, y = cy - height / 2.0;
    spiral_ui_rim(cr, x, y, width, height, 3, ink, 0.9, 1.4);
    spiral_ui_box(cr, x + width + 1, cy - 2, 2, 4, 1, ink, 0.9);
    spiral_ui_box(cr, x + 2.5, y + 2.5, (width - 5) * clamp01(battery_pct / 100.0),
                  height - 5, 1, ink, 1.0);
}

static void draw_center_input_shaped(cairo_t *cr, const struct spiral_config *cfg,
                                     enum spiral_cell_shape shape,
                                     const struct spiral_center_spec *input,
                                     double side, double pad,
                                     struct spiral_ui_rgb ink, struct spiral_ui_rgb warn) {
    if (!input) return;
    bool is_diamond = (shape == CELL_SHAPE_DIAMOND);
    bool centered_shape = (is_diamond || shape == CELL_SHAPE_CIRCLE || shape == CELL_SHAPE_HEXAGON);
    bool has_chrome = (side >= SPIRAL_DS_SUBLINE_MIN_PX);
    double width = side - 2 * pad;
    double size = fmin(16.0, fmax(9.5, side * (is_diamond ? 0.055 : 0.072)));

    double head_x = pad, head_w = width;
    double hint_x = pad, hint_w = width;
    double head_y = side * 0.34;
    double hint_y = side - pad - size * 0.45;
    double box_top = has_chrome ? (side * 0.425) : pad;
    double box_bot = has_chrome
                     ? (input->hint[0] ? (side - pad - size * 1.25) : (side - pad))
                     : (side - pad);
    double left_x = pad + 2;
    double avail_w = width - 4;
    PangoAlignment align = centered_shape ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT;

    if (is_diamond) {
        head_x = side * 0.20;
        head_w = side * 0.60;
        head_y = side * 0.32;
        left_x = side * 0.20;
        avail_w = side * 0.60;
        box_top = side * 0.40;
        box_bot = input->hint[0] ? (side * 0.69) : (side * 0.74);
        hint_x = side * 0.24;
        hint_w = side * 0.52;
        hint_y = side * 0.75;
    } else if (centered_shape) {
        head_y = side * 0.31;
        box_top = side * 0.39;
        hint_y = side - pad - size * 0.35;
        box_bot = input->hint[0] ? (hint_y - size * 0.95) : (side - pad);
    }

    if (has_chrome) {
        if (centered_shape) {
            double iy = is_diamond ? (side * 0.20) : (side * 0.17);
            spiral_ui_draw_icon(cr, input->icon, side * 0.5, iy, size * 1.35, ink, 1.0);
        } else {
            spiral_ui_draw_icon(cr, input->icon, pad + size * 0.75, pad + size * 0.75, size * 1.4, ink, 1.0);
        }
        spiral_ui_label(cr, cfg, input->heading, head_x, head_y, head_w, size * 1.22,
                        PANGO_WEIGHT_BOLD, align, PANGO_ELLIPSIZE_END, ink, 1.0);
        if (input->hint[0]) {
            spiral_ui_label(cr, cfg, input->hint, hint_x, hint_y, hint_w, size * 0.85,
                            PANGO_WEIGHT_MEDIUM, align, PANGO_ELLIPSIZE_END,
                            input->hint_is_error ? warn : ink, input->hint_is_error ? 1.0 : 0.78);
        }
    }

    if (box_bot < box_top + size * 1.25) {
        box_bot = fmin(side - 4.0, box_top + size * 1.25);
    }
    double box_h = box_bot - box_top;
    double cy = box_top + box_h * 0.5;

    if (input->swatch_hex && input->swatch_hex[0]) {
        double sw = fmin(20.0, fmax(12.0, size * 1.15));
        struct spiral_ui_rgb sc = spiral_is_valid_hex_color(input->swatch_hex)
                                  ? spiral_ui_hex_rgb(input->swatch_hex) : ink;
        spiral_ui_box(cr, left_x, cy - sw * 0.5, sw, sw, sw * 0.28, sc, 1.0);
        spiral_ui_rim(cr, left_x, cy - sw * 0.5, sw, sw, sw * 0.28, ink, 0.35, 1.0);
        left_x += sw + 8;
        avail_w -= sw + 8;
    }
    if (avail_w < 8.0) avail_w = 8.0;

    const char *text = input->text ? input->text : "";
    double text_w = fmax(8.0, avail_w - 3.0);

    PangoLayout *line = pango_cairo_create_layout(cr);
    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, cfg->font_family);
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(line, font);
    pango_font_description_free(font);
    pango_layout_set_width(line, (int)(text_w * PANGO_SCALE));
    pango_layout_set_wrap(line, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_alignment(line, PANGO_ALIGN_LEFT);

    if (!text[0] && input->placeholder && input->placeholder[0]) {
        char *ph = g_utf8_make_valid(input->placeholder, -1);
        pango_layout_set_text(line, ph, -1);
        g_free(ph);
        int ph_h = 0;
        pango_layout_get_pixel_size(line, NULL, &ph_h);
        double py = box_top + fmax(0.0, (box_h - ph_h) * 0.5);
        cairo_save(cr);
        cairo_rectangle(cr, left_x - 1, box_top, avail_w + 4, box_h);
        cairo_clip(cr);
        cairo_move_to(cr, left_x, py);
        set_rgb(cr, ink, 0.62);
        pango_cairo_show_layout(cr, line);
        cairo_new_path(cr);
        spiral_ui_box(cr, left_x, py + 1.0, 2.0, fmin(size * 1.1, box_h), 1.0, ink, 1.0);
        cairo_restore(cr);
        g_object_unref(line);
        return;
    }

    if (input->read_only) {
        pango_layout_set_alignment(line, align);
        pango_layout_set_height(line, (int)(box_h * PANGO_SCALE));
        pango_layout_set_ellipsize(line, PANGO_ELLIPSIZE_END);
    }
    char *valid = g_utf8_make_valid(text, -1);
    int vlen = (int)strlen(valid);
    pango_layout_set_text(line, valid, vlen);
    g_free(valid);
    int th = 0;
    pango_layout_get_pixel_size(line, NULL, &th);

    double caret_x = 0, caret_y = 0, caret_h = 0;
    double ty = box_top;
    if (!input->read_only) {
        PangoRectangle strong_pos;
        pango_layout_get_cursor_pos(line, vlen, &strong_pos, NULL);
        caret_x = fmin((double)strong_pos.x / PANGO_SCALE, avail_w - 2.0);
        caret_y = (double)strong_pos.y / PANGO_SCALE;
        caret_h = (double)strong_pos.height / PANGO_SCALE;
        if (caret_h < size * 0.9) caret_h = size * 1.05;
        if (th > box_h) ty = fmin(box_top, box_bot - (caret_y + caret_h));
    }

    cairo_save(cr);
    cairo_rectangle(cr, left_x - 1, box_top, avail_w + 4, box_h);
    cairo_clip(cr);
    cairo_move_to(cr, left_x, ty);
    set_rgb(cr, ink, 1.0);
    pango_cairo_show_layout(cr, line);
    cairo_new_path(cr);
    if (!input->read_only) {
        spiral_ui_box(cr, left_x + caret_x, ty + caret_y, 2.0, caret_h, 1.0, ink, 1.0);
    }
    cairo_restore(cr);
    g_object_unref(line);
}

void spiral_ui_draw_center_input(cairo_t *cr, const struct spiral_config *cfg,
                                 const struct spiral_center_spec *input,
                                 double side, double pad,
                                 struct spiral_ui_rgb ink, struct spiral_ui_rgb warn) {
    enum spiral_cell_shape shape = cfg ? cfg->theme.cell_shape : CELL_SHAPE_ROUNDED;
    draw_center_input_shaped(cr, cfg, shape, input, side, pad, ink, warn);
}

void spiral_ui_draw_tile_backdrop(cairo_t *cr, const struct spiral_config *cfg,
                                  const struct spiral_layout *layout,
                                  int rank, const struct spiral_tile_spec *tile,
                                  bool active, bool active_is_keyboard,
                                  const struct spiral_center_spec *center_input,
                                  cairo_surface_t *tile_backdrop) {
    if (!cr || !cfg || !layout || !tile || rank < 0 || rank >= layout->cell_count) return;
    const struct spiral_theme *theme = &cfg->theme;
    enum spiral_cell_shape shape = theme->cell_shape;
    const struct spiral_rect *rc = &layout->rects[rank];
    double side = rc->w;
    double radius = fmin(SPIRAL_DS_RADIUS_MAX, side * SPIRAL_DS_RADIUS_RATIO);
    double pad_ratio = SPIRAL_DS_PAD_RATIO;
    bool centered_shape = (shape == CELL_SHAPE_DIAMOND || shape == CELL_SHAPE_CIRCLE ||
                           shape == CELL_SHAPE_HEXAGON);
    if (shape == CELL_SHAPE_CIRCLE) pad_ratio = 0.165;
    else if (shape == CELL_SHAPE_HEXAGON) pad_ratio = 0.18;
    else if (shape == CELL_SHAPE_DIAMOND) pad_ratio = 0.25;
    else if (shape == CELL_SHAPE_OCTAGON) pad_ratio = 0.125;
    double pad = round(side * pad_ratio);
    double opacity = theme->opacity;
    if (opacity < 0.20) opacity = 0.20;
    if (opacity > 1.00) opacity = 1.00;
    bool glass = (tile_backdrop != NULL && opacity < 0.999);

    struct spiral_ui_rgb accent = spiral_ui_hex_rgb(theme->accent_hex);
    struct spiral_ui_rgb text = spiral_ui_hex_rgb(theme->text_hex);
    struct spiral_ui_rgb border = spiral_ui_hex_rgb(theme->border_hex);
    struct spiral_ui_rgb ok = spiral_ui_hex_rgb(theme->ok_hex);
    struct spiral_ui_rgb warn = spiral_ui_hex_rgb(theme->warn_hex);

    bool core = (rank == 0);
    bool tiny = (side < SPIRAL_DS_TINY_PX);
    bool compact = (side < SPIRAL_DS_COMPACT_PX);
    struct spiral_ui_rgb on_accent = spiral_ui_contrast_ink(accent);
    struct spiral_ui_rgb ink = core ? on_accent : (tile->muted ? spiral_ui_hex_rgb(theme->muted_hex) : text);
    struct spiral_ui_rgb muted = core ? spiral_ui_lerp_rgb(on_accent, accent, 0.23) : spiral_ui_hex_rgb(theme->muted_hex);
    struct spiral_ui_rgb icon = core ? ink :
                                (tile->is_danger || tile->is_alert) ? warn :
                                tile->accent_hex[0] ? spiral_ui_hex_rgb(tile->accent_hex) : accent;

    cairo_save(cr);
    cairo_translate(cr, rc->x, rc->y);

    if (active && (!core || active_is_keyboard || center_input)) {
        double d = (layout->gap > 0)
                   ? fmin(SPIRAL_DS_FOCUS_OFFSET_MAX, fmax(1.5, layout->gap * SPIRAL_DS_FOCUS_GAP_RATIO))
                   : 0.0;
        spiral_ui_shape_rim(cr, shape, -d, -d, side + 2 * d, side + 2 * d, radius + d,
                            tile->is_danger ? warn : accent, 1.0, SPIRAL_DS_FOCUS_STROKE);
    }

    cairo_save(cr);
    cairo_new_path(cr);
    spiral_ui_shape_path(cr, shape, 0, 0, side, side, radius);
    cairo_clip(cr);

    if (glass) {
        cairo_set_source_surface(cr, tile_backdrop, -rc->x, -rc->y);
        cairo_paint(cr);
    }

    bool has_thumb = false;
    bool has_text_preview = false;
    cairo_surface_t *thumb_surf = NULL;
    if (!core && !tiny && tile->thumb_path[0]) {
        thumb_surf = get_thumb_surface(tile->thumb_path, (int)ceil(side));
        has_thumb = (thumb_surf != NULL);
    }

    if (core) {
        double core_alpha = glass ? fmin(1.0, opacity + 0.08) : opacity;
        spiral_ui_draw_core_alpha(cr, side, accent, core_alpha);
        if (glass) {
            spiral_ui_shape_rim(cr, shape, 0, 0, side, side, radius, ink, 0.16, SPIRAL_DS_BORDER_STROKE);
        }
    } else if (has_thumb) {
        cairo_save(cr);
        cairo_scale(cr, side / (double)cairo_image_surface_get_width(thumb_surf),
                    side / (double)cairo_image_surface_get_height(thumb_surf));
        cairo_set_source_surface(cr, thumb_surf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_paint_with_alpha(cr, 0.96);
        cairo_restore(cr);

        cairo_pattern_t *scrim = cairo_pattern_create_linear(0, side * 0.28, 0, side);
        cairo_pattern_add_color_stop_rgba(scrim, 0.0, 0.0, 0.0, 0.0, 0.0);
        cairo_pattern_add_color_stop_rgba(scrim, 0.55, 0.0, 0.0, 0.0, 0.42);
        cairo_pattern_add_color_stop_rgba(scrim, 1.0, 0.0, 0.0, 0.0, 0.80);
        cairo_set_source(cr, scrim);
        cairo_paint(cr);
        cairo_pattern_destroy(scrim);

        spiral_ui_shape_rim(cr, shape, 0, 0, side, side, radius,
                            active ? accent : border, active ? 0.95 : 0.72,
                            SPIRAL_DS_BORDER_STROKE);
        ink = (struct spiral_ui_rgb){ 1.0, 1.0, 1.0 };
        muted = (struct spiral_ui_rgb){ 0.86, 0.89, 0.93 };
    } else {
        double fill_alpha = active ? fmin(1.0, opacity + 0.08) : opacity;
        set_rgb(cr, spiral_ui_hex_rgb(active ? theme->surface_hover_hex : theme->surface_hex), fill_alpha);
        cairo_paint(cr);
        cairo_pattern_t *light = cairo_pattern_create_radial(0, 0, 0, 0, 0, side * 0.95);
        double ga = tile->muted ? SPIRAL_DS_GLOW_MUTED_ALPHA : SPIRAL_DS_GLOW_ALPHA;
        cairo_pattern_add_color_stop_rgba(light, 0, icon.r, icon.g, icon.b, ga);
        cairo_pattern_add_color_stop_rgba(light, 1, icon.r, icon.g, icon.b, 0);
        cairo_set_source(cr, light);
        cairo_paint(cr);
        cairo_pattern_destroy(light);
        if (glass) {
            spiral_ui_shape_rim(cr, shape, 1, 1, side - 2, side - 2, radius - 1,
                                (struct spiral_ui_rgb){1.0, 1.0, 1.0}, 0.06, 1.0);
        }
        spiral_ui_shape_rim(cr, shape, 0, 0, side, side, radius,
                            (tile->is_alert || tile->is_danger) ? warn : border,
                            glass ? 0.85 : 1.0, SPIRAL_DS_BORDER_STROKE);
        has_text_preview = (tile->preview_text[0] != '\0' && side >= 104.0);
    }

    if (core && center_input) {
        draw_center_input_shaped(cr, cfg, shape, center_input, side, pad, ink, warn);
        cairo_restore(cr);
        cairo_restore(cr);
        return;
    }

    double s = fmin(SPIRAL_DS_ICON_MAX,
                    side * (tiny ? SPIRAL_DS_ICON_TINY_RATIO :
                            compact ? SPIRAL_DS_ICON_COMPACT_RATIO : SPIRAL_DS_ICON_FULL_RATIO));
    if (centered_shape && !tiny) s *= 0.88;
    double cx = (tiny || centered_shape) ? side / 2.0 : pad + s / 2.0;
    double cy = tiny ? side * 0.39 :
                (shape == CELL_SHAPE_DIAMOND) ? side * 0.33 :
                centered_shape ? side * 0.30 : pad + s / 2.0;
    if (has_thumb && spiral_is_video_file(tile->thumb_path)) {
        /* Subtle play badge on video thumbnails */
        double br = fmin(20.0, side * 0.12);
        cairo_new_path(cr);
        cairo_arc(cr, side * 0.5, side * 0.42, br, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.56);
        cairo_fill(cr);
        spiral_ui_draw_icon(cr, DS_ICON_PLAY, side * 0.5 + 1.0, side * 0.42, br * 1.15,
                            (struct spiral_ui_rgb){1.0, 1.0, 1.0}, 0.95);
    } else if (has_thumb || has_text_preview) {
        /* Thumbnail or opening text fills the upper tile cleanly without duplicate file icon. */
    } else if (tile->icon_path[0]) {
        double draw_s = tiny ? fmin(36.0, side * 0.44) : fmin(56.0, s * 1.25);
        cairo_surface_t *ic = get_icon_surface(tile->icon_path, (int)ceil(draw_s));
        if (ic) {
            double iw = cairo_image_surface_get_width(ic);
            double ih = cairo_image_surface_get_height(ic);
            if (core) {
                double pad_b = draw_s * 0.14;
                spiral_ui_box(cr, cx - draw_s * 0.5 - pad_b, cy - draw_s * 0.5 - pad_b,
                              draw_s + pad_b * 2.0, draw_s + pad_b * 2.0,
                              draw_s * 0.28, spiral_ui_hex_rgb(theme->bg_hex), 0.88);
            }
            cairo_save(cr);
            cairo_translate(cr, cx - draw_s * 0.5, cy - draw_s * 0.5);
            cairo_scale(cr, draw_s / iw, draw_s / ih);
            cairo_set_source_surface(cr, ic, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
            cairo_paint_with_alpha(cr, tile->muted ? 0.65 : 1.0);
            cairo_restore(cr);
            cairo_new_path(cr);
        } else {
            spiral_ui_draw_icon(cr, tile->icon, cx, cy, s, icon, tile->muted ? 0.65 : 1.0);
        }
    } else if (tile->is_color && !core) {
        double sw = fmin(38.0, side * (tiny ? 0.34 : compact ? 0.20 : 0.15));
        struct spiral_ui_rgb sc = tile->accent_hex[0] ? spiral_ui_hex_rgb(tile->accent_hex) : accent;
        spiral_ui_box(cr, cx - sw * 0.5, cy - sw * 0.5, sw, sw, sw * 0.28, sc, 1.0);
        spiral_ui_rim(cr, cx - sw * 0.5, cy - sw * 0.5, sw, sw, sw * 0.28, text, 0.25, 1.0);
    } else {
        spiral_ui_draw_icon(cr, tile->icon, cx, cy, s, icon, tile->muted ? 0.65 : 1.0);
    }

    double key = round(fmin(SPIRAL_DS_KEYCAP_MAX, fmax(SPIRAL_DS_KEYCAP_MIN, side * SPIRAL_DS_KEYCAP_RATIO)));
    bool show_num = cfg->show_numbers && rank < 9 && !tiny;
    if (show_num) {
        char num[12];
        snprintf(num, sizeof(num), "%d", rank + 1);
        double x = centered_shape ? (side - key) * 0.5 : (side - pad - key);
        double y = centered_shape ? (side * 0.10) : pad;
        spiral_ui_box(cr, x, y, key, key, key * 0.27, ink, core ? 0.09 : 0.045);
        spiral_ui_rim(cr, x, y, key, key, key * 0.27, ink, 0.12, 1.0);
        spiral_ui_label(cr, cfg, num, x, y + key / 2.0, key, fmax(10.0, key * 0.53),
                        PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END,
                        core ? ink : muted, 1.0);
    }
    if (side >= SPIRAL_DS_STATUS_MIN_PX && (tile->pinned || tile->has_dot)) {
        double status_x = centered_shape
                          ? (side * 0.5 + (show_num ? key * 0.5 + 10 : 0))
                          : (side - pad - (show_num ? key + 13 : 7));
        double status_y = centered_shape
                          ? (shape == CELL_SHAPE_DIAMOND ? side * 0.84 : side - pad + 4)
                          : (pad + key / 2.0);
        if (centered_shape && !show_num) status_x = side * 0.5;
        draw_status_badges(cr, tile->pinned, tile->has_dot, tile->dot_ok,
                           status_x, status_y, ink,
                           core ? ink : ok, core ? ink : warn);
    }

    double width = side - pad * 2;
    double title_ratio = tile->title_scale > 0.0 ? tile->title_scale : 0.12;
    if (shape == CELL_SHAPE_DIAMOND && title_ratio < 0.15) title_ratio = 0.095;
    else if (centered_shape && title_ratio < 0.15) title_ratio = 0.108;
    double title_size = fmin(tile->title_scale > 0.15 ? 58.0 : 34.0, fmax(11.5, side * title_ratio));
    double sub_size = fmin(17.5, fmax(10.0, side * (shape == CELL_SHAPE_DIAMOND ? 0.056 : 0.068)));
    double bottom = side - pad;
    PangoAlignment align = centered_shape ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT;

    if (tiny) {
        if (side >= 44) {
            spiral_ui_label(cr, cfg, tile->title, 2, side * 0.78, side - 4, fmin(11.0, side * 0.16),
                            PANGO_WEIGHT_SEMIBOLD, PANGO_ALIGN_CENTER, PANGO_ELLIPSIZE_END, ink, 1.0);
        }
    } else if (tile->wrap_title) {
        bool diamond = shape == CELL_SHAPE_DIAMOND;
        double wx = diamond ? side * 0.18 : pad;
        double ww = diamond ? side * 0.64 : width;
        double top = centered_shape ? side * (diamond ? 0.42 : 0.40) : pad + s + 6.0;
        double end = centered_shape ? side * (diamond ? 0.70 : 0.76) : bottom - 9.0;
        draw_wrapped_title(cr, cfg, tile->long_title ? tile->long_title : tile->title,
                           wx, top, ww, end - top, fmin(24.0, fmax(11.0, side * 0.10)),
                           align, ink);
        if (tile->meter >= 0.0) {
            double mw = centered_shape ? ww * 0.7 : width;
            double mx = centered_shape ? (side - mw) * 0.5 : pad;
            double my = centered_shape ? end + 4.0 : bottom - 4.0;
            spiral_ui_box(cr, mx, my, mw, 4, 2, ink, 0.13);
            spiral_ui_box(cr, mx, my, mw * clamp01(tile->meter), 4, 2, icon, 1.0);
        }
    } else if (centered_shape) {
        bool show_sub = (side >= SPIRAL_DS_SUBLINE_MIN_PX);
        bool show_meter = (tile->meter >= 0.0 && side >= SPIRAL_DS_SUBLINE_MIN_PX);
        double title_cy = (shape == CELL_SHAPE_DIAMOND) ? side * 0.56 : side * 0.58;
        double sub_cy = (shape == CELL_SHAPE_DIAMOND) ? side * 0.70 : side * 0.72;
        double title_x = (shape == CELL_SHAPE_DIAMOND) ? side * 0.14 : pad;
        double title_w = (shape == CELL_SHAPE_DIAMOND) ? side * 0.72 : width;
        double sub_x = (shape == CELL_SHAPE_DIAMOND) ? side * 0.22 : pad;
        double sub_w = (shape == CELL_SHAPE_DIAMOND) ? side * 0.56 : width;
        if (has_text_preview) {
            draw_text_preview(cr, cfg, shape, tile->preview_text, side, pad,
                              title_cy - title_size * 0.72, muted, 0.78);
        }
        spiral_ui_label(cr, cfg, tile->title, title_x, title_cy, title_w, title_size,
                        PANGO_WEIGHT_BOLD, align, PANGO_ELLIPSIZE_END, ink, 1.0);
        if (show_sub) {
            spiral_ui_label(cr, cfg, tile->subline, sub_x, sub_cy, sub_w, sub_size,
                            PANGO_WEIGHT_NORMAL, align,
                            tile->is_path ? PANGO_ELLIPSIZE_START : PANGO_ELLIPSIZE_END, muted, 1.0);
        }
        if (show_meter) {
            double mw = sub_w * 0.78;
            double mx = (side - mw) * 0.5;
            double my = sub_cy + sub_size * 0.9;
            spiral_ui_box(cr, mx, my, mw, 4, 2, ink, 0.13);
            spiral_ui_box(cr, mx, my, mw * clamp01(tile->meter), 4, 2, icon, 1.0);
        }
    } else {
        bool show_sub = (side >= SPIRAL_DS_SUBLINE_MIN_PX);
        bool show_meter = (tile->meter >= 0.0 && side >= SPIRAL_DS_SUBLINE_MIN_PX);
        double offset = show_sub ? sub_size * 1.65 : 0.0;
        if (show_meter) offset += 9.0;
        double title_cy = bottom - offset - title_size * 0.59;
        if (has_text_preview) {
            draw_text_preview(cr, cfg, shape, tile->preview_text, side, pad,
                              title_cy - title_size * 0.78, muted, 0.78);
        }
        spiral_ui_label(cr, cfg, tile->title, pad, title_cy, width, title_size,
                        PANGO_WEIGHT_BOLD, align, PANGO_ELLIPSIZE_END, ink, 1.0);
        if (show_meter) {
            spiral_ui_label(cr, cfg, tile->subline, pad, bottom - sub_size * 0.56 - 9.0, width, sub_size,
                            PANGO_WEIGHT_NORMAL, align,
                            tile->is_path ? PANGO_ELLIPSIZE_START : PANGO_ELLIPSIZE_END, muted, 1.0);
            spiral_ui_box(cr, pad, bottom - 4, width, 4, 2, ink, 0.13);
            spiral_ui_box(cr, pad, bottom - 4, width * clamp01(tile->meter), 4, 2, icon, 1.0);
        } else if (show_sub) {
            spiral_ui_label(cr, cfg, tile->subline, pad, bottom - sub_size * 0.56, width, sub_size,
                            PANGO_WEIGHT_NORMAL, align,
                            tile->is_path ? PANGO_ELLIPSIZE_START : PANGO_ELLIPSIZE_END, muted, 1.0);
        }
    }

    cairo_restore(cr);
    cairo_restore(cr);
}

void spiral_ui_draw_tile(cairo_t *cr, const struct spiral_config *cfg,
                         const struct spiral_layout *layout,
                         int rank, const struct spiral_tile_spec *tile,
                         bool active, bool active_is_keyboard,
                         const struct spiral_center_spec *center_input) {
    spiral_ui_draw_tile_backdrop(cr, cfg, layout, rank, tile, active,
                                 active_is_keyboard, center_input, NULL);
}

void spiral_ui_render_screen(cairo_t *cr, const struct spiral_config *cfg,
                             const struct spiral_layout *layout,
                             const struct spiral_screen_spec *screen) {
    if (!cr || !cfg || !layout || !screen) return;
    double scale = 1.0, scale_y = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &scale, &scale_y);
    bool has_wp = ensure_wallpaper_cache(cfg, layout->output_w, layout->output_h, scale);
    cairo_surface_t *tile_bg = NULL;
    if (has_wp) {
        cairo_set_source_surface(cr, wallpaper, 0, 0);
        cairo_paint(cr);
        set_rgb(cr, spiral_ui_hex_rgb(cfg->theme.bg_hex), 0.16);
        cairo_paint(cr);
        tile_bg = blurred ? blurred : wallpaper;
    } else {
        set_rgb(cr, spiral_ui_hex_rgb(cfg->theme.bg_hex), 1.0);
        cairo_paint(cr);
    }

    for (int rank = 0; rank < screen->tile_count && rank < layout->cell_count; rank++) {
        bool active = (rank == screen->selected_rank);
        const struct spiral_center_spec *input =
            (rank == 0 && screen->has_center_input) ? &screen->center_input : NULL;
        spiral_ui_draw_tile_backdrop(cr, cfg, layout, rank, &screen->tiles[rank],
                                     active, screen->active_is_keyboard, input, tile_bg);
    }
}
