#include "spiral_layout.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int min_int(int a, int b) { return a < b ? a : b; }
static int max_int(int a, int b) { return a > b ? a : b; }

static const int MAX_CELLS_PRESETS[] = { 9, 25, 49, 81 };
static const int MAX_CELLS_PRESET_COUNT =
    (int)(sizeof(MAX_CELLS_PRESETS) / sizeof(MAX_CELLS_PRESETS[0]));

static const int CELL_SIZE_PRESETS[] = { 0, 96, 128, 160, 192, 224, 256, 320 };
static const int CELL_SIZE_PRESET_COUNT =
    (int)(sizeof(CELL_SIZE_PRESETS) / sizeof(CELL_SIZE_PRESETS[0]));

int spiral_normalize_max_cells(int count) {
    if (count < 1) return 9;
    if (count > SPIRAL_MAX_CELLS) return SPIRAL_MAX_CELLS;
    return count;
}

int spiral_step_max_cells(int current, int dir) {
    int cur = spiral_normalize_max_cells(current);
    if (dir >= 0) {
        for (int i = 0; i < MAX_CELLS_PRESET_COUNT; i++) {
            if (MAX_CELLS_PRESETS[i] > cur) return MAX_CELLS_PRESETS[i];
        }
        return MAX_CELLS_PRESETS[MAX_CELLS_PRESET_COUNT - 1];
    }
    for (int i = MAX_CELLS_PRESET_COUNT - 1; i >= 0; i--) {
        if (MAX_CELLS_PRESETS[i] < cur) return MAX_CELLS_PRESETS[i];
    }
    return MAX_CELLS_PRESETS[0];
}

int spiral_normalize_cell_size(int size) {
    if (size <= 0) return 0;
    if (size < SPIRAL_CELL_SIZE_MIN) return SPIRAL_CELL_SIZE_MIN;
    if (size > SPIRAL_CELL_SIZE_MAX) return SPIRAL_CELL_SIZE_MAX;
    return size;
}

int spiral_next_cell_size_preset(int current, int dir) {
    int cur = spiral_normalize_cell_size(current);
    if (dir >= 0) {
        for (int i = 0; i < CELL_SIZE_PRESET_COUNT; i++) {
            if (CELL_SIZE_PRESETS[i] > cur) return CELL_SIZE_PRESETS[i];
        }
        return CELL_SIZE_PRESETS[CELL_SIZE_PRESET_COUNT - 1];
    }
    for (int i = CELL_SIZE_PRESET_COUNT - 1; i >= 0; i--) {
        if (CELL_SIZE_PRESETS[i] < cur) return CELL_SIZE_PRESETS[i];
    }
    return CELL_SIZE_PRESETS[0];
}

double spiral_normalize_cell_shrink(double shrink) {
    if (shrink < 0.0 || isnan(shrink)) return 0.0;
    if (shrink > SPIRAL_CELL_SHRINK_MAX) return SPIRAL_CELL_SHRINK_MAX;
    return shrink;
}

int spiral_normalize_cell_gap(int gap) {
    if (gap < 0) return -1;
    if (gap > SPIRAL_CELL_GAP_MAX) return SPIRAL_CELL_GAP_MAX;
    return gap;
}

static int auto_gap_for(int cell_size, int count) {
    int cap = (count <= 9) ? 16 : 10;
    int g = cell_size / 15;
    if (g > cap) g = cap;
    if (g < 2 && cell_size >= 16) g = 2;
    return g;
}

static bool rect_clear_of_placed(int x, int y, int w,
                                 const struct spiral_rect *placed, int count, int gap) {
    for (int j = 0; j < count; j++) {
        const struct spiral_rect *p = &placed[j];
        if (!(x >= p->x + p->w + gap || p->x >= x + w + gap ||
              y >= p->y + p->h + gap || p->y >= y + w + gap)) {
            return false;
        }
    }
    return true;
}

/* Place `count` square cells along the CCW screen-space Archimedean spiral equation:
 *   r(theta) = r1 + b * theta
 *   x(theta) = cx0 + r(theta) * cos(theta)
 *   y(theta) = cy0 - r(theta) * sin(theta)
 * Rank 0 sits at the origin, rank 1 sits at theta = 0 (directly right, exact `gap`),
 * and each subsequent rank advances monotonically along theta until clear of all
 * previously placed integer rects by at least `gap` pixels (refined via bisection). */
static void place_spiral_rects(int cell_size, int gap, double shrink, int count,
                               struct spiral_rect *out,
                               int *out_bx, int *out_by, int *out_bw, int *out_bh) {
    if (count <= 0) {
        *out_bx = *out_by = *out_bw = *out_bh = 0;
        return;
    }

    int sizes[SPIRAL_MAX_CELLS];
    double span = (count > 1) ? ((double)(count - 1) / 8.0) : 1.0;
    if (span < 1.0) span = 1.0;

    double avg_sum = 0.0;
    for (int i = 0; i < count; i++) {
        int w = cell_size;
        if (shrink > 0.0 && i > 0) {
            double scale = exp(-shrink * (double)i / span);
            w = (int)llround((double)cell_size * scale);
            if (w < 1) w = 1;
        }
        sizes[i] = w;
        if (i > 0) avg_sum += (double)w;
    }

    int w0 = sizes[0];
    out[0].x = -w0 / 2;
    out[0].y = -w0 / 2;
    out[0].w = w0;
    out[0].h = w0;

    int min_x = out[0].x;
    int min_y = out[0].y;
    int max_x = out[0].x + w0;
    int max_y = out[0].y + w0;

    if (count >= 2) {
        double cx0 = (double)out[0].x + (double)w0 * 0.5;
        double cy0 = (double)out[0].y + (double)w0 * 0.5;
        int w1 = sizes[1];
        out[1].x = out[0].x + w0 + gap;
        out[1].y = out[0].y + (w0 - w1) / 2;
        out[1].w = w1;
        out[1].h = w1;
        if (out[1].x < min_x) min_x = out[1].x;
        if (out[1].y < min_y) min_y = out[1].y;
        if (out[1].x + w1 > max_x) max_x = out[1].x + w1;
        if (out[1].y + w1 > max_y) max_y = out[1].y + w1;

        double r1 = ((double)out[1].x + (double)w1 * 0.5) - cx0;
        double avg_s = avg_sum / (double)(count - 1);
        double b = ((avg_s + (double)gap) * 1.15) / (2.0 * M_PI);
        if (b < 0.5) b = 0.5;

        double theta = 0.0;
        for (int i = 2; i < count; i++) {
            int wi = sizes[i];
            int placed_x = 0, placed_y = 0;
            bool found = false;

            for (int iter = 0; iter < 200000; iter++) {
                double r = r1 + b * theta;
                double ds = fmax(1.0, 0.08 * (double)(wi + gap));
                double dtheta = ds / hypot(r, b);
                if (dtheta > 0.06) dtheta = 0.06;
                theta += dtheta;

                r = r1 + b * theta;
                int x = (int)llround(cx0 + r * cos(theta) - (double)wi * 0.5);
                int y = (int)llround(cy0 - r * sin(theta) - (double)wi * 0.5);
                if (rect_clear_of_placed(x, y, wi, out, i, gap)) {
                    double lo = theta - dtheta;
                    double hi = theta;
                    placed_x = x;
                    placed_y = y;
                    for (int step = 0; step < 8; step++) {
                        double mid = 0.5 * (lo + hi);
                        double rm = r1 + b * mid;
                        int xm = (int)llround(cx0 + rm * cos(mid) - (double)wi * 0.5);
                        int ym = (int)llround(cy0 - rm * sin(mid) - (double)wi * 0.5);
                        if (rect_clear_of_placed(xm, ym, wi, out, i, gap)) {
                            hi = mid;
                            placed_x = xm;
                            placed_y = ym;
                        } else {
                            lo = mid;
                        }
                    }
                    theta = hi;
                    found = true;
                    break;
                }
            }

            if (!found) {
                double r = r1 + b * theta;
                placed_x = (int)llround(cx0 + r * cos(theta) - (double)wi * 0.5);
                placed_y = (int)llround(cy0 - r * sin(theta) - (double)wi * 0.5);
            }

            out[i].x = placed_x;
            out[i].y = placed_y;
            out[i].w = wi;
            out[i].h = wi;
            if (placed_x < min_x) min_x = placed_x;
            if (placed_y < min_y) min_y = placed_y;
            if (placed_x + wi > max_x) max_x = placed_x + wi;
            if (placed_y + wi > max_y) max_y = placed_y + wi;
        }
    }

    *out_bx = min_x;
    *out_by = min_y;
    *out_bw = max_x - min_x;
    *out_bh = max_y - min_y;
}

/* The center cell sits mid-screen, so the longer side of the spiral sets the space
 * needed on both sides of it. */
static bool spiral_fits(int cell_size, int gap, double shrink, int count,
                        int avail_w, int avail_h, struct spiral_rect *scratch) {
    int bx, by, bw, bh;
    place_spiral_rects(cell_size, gap, shrink, count, scratch, &bx, &by, &bw, &bh);
    const struct spiral_rect *c = &scratch[0];
    int reach_x = max_int(c->x - bx, bx + bw - (c->x + c->w));
    int reach_y = max_int(c->y - by, by + bh - (c->y + c->h));
    return c->w + 2 * reach_x <= avail_w && c->h + 2 * reach_y <= avail_h;
}

void spiral_compute_layout(struct spiral_layout *layout, int count,
                           int output_w, int output_h, int top_margin, int bottom_margin,
                           int fixed_cell_size, double cell_shrink, int fixed_gap) {
    if (!layout) {
        return;
    }
    if (count < 0) count = 0;
    if (count > SPIRAL_MAX_CELLS) count = SPIRAL_MAX_CELLS;

    layout->cell_count = count;
    layout->output_w = output_w;
    layout->output_h = output_h;

    int h_margin = min_int(48, output_w / 10);
    int avail_w = max_int(1, output_w - h_margin);
    int avail_h = max_int(1, output_h - top_margin - bottom_margin);
    int side = min_int(avail_w, avail_h);

    if (count == 0) {
        layout->cell_size = 0;
        layout->gap = 0;
        layout->bounds_x = output_w / 2;
        layout->bounds_y = top_margin + avail_h / 2;
        layout->bounds_w = 0;
        layout->bounds_h = 0;
        layout->bounds_size = 0;
        return;
    }

    int req_gap = spiral_normalize_cell_gap(fixed_gap);
    double shrink = spiral_normalize_cell_shrink(cell_shrink);
    struct spiral_rect scratch[SPIRAL_MAX_CELLS];

    int max_auto = (count < 9) ? max_int(1, (int)llround((double)side * 0.28)) : side;
    int cell_size = 1;
    int gap = (req_gap >= 0) ? req_gap : auto_gap_for(1, count);

    if (fixed_cell_size > 0) {
        int target = spiral_normalize_cell_size(fixed_cell_size);
        int target_gap = (req_gap >= 0) ? req_gap : auto_gap_for(target, count);
        if (spiral_fits(target, target_gap, shrink, count, avail_w, avail_h, scratch)) {
            cell_size = target;
            gap = target_gap;
        } else {
            int lo = 1, hi = target;
            bool found = false;
            while (lo <= hi) {
                int mid = lo + (hi - lo) / 2;
                int g = (req_gap >= 0) ? req_gap : auto_gap_for(mid, count);
                if (spiral_fits(mid, g, shrink, count, avail_w, avail_h, scratch)) {
                    cell_size = mid;
                    gap = g;
                    found = true;
                    lo = mid + 1;
                } else {
                    hi = mid - 1;
                }
            }
            if (!found && req_gap > 0) {
                int glo = 0, ghi = req_gap;
                cell_size = 1;
                gap = 0;
                while (glo <= ghi) {
                    int gmid = glo + (ghi - glo) / 2;
                    if (spiral_fits(1, gmid, shrink, count, avail_w, avail_h, scratch)) {
                        gap = gmid;
                        glo = gmid + 1;
                    } else {
                        ghi = gmid - 1;
                    }
                }
            }
        }
    } else {
        int lo = 1, hi = max_auto;
        bool found = false;
        while (lo <= hi) {
            int mid = lo + (hi - lo) / 2;
            int g = (req_gap >= 0) ? req_gap : auto_gap_for(mid, count);
            if (spiral_fits(mid, g, shrink, count, avail_w, avail_h, scratch)) {
                cell_size = mid;
                gap = g;
                found = true;
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
        if (!found && req_gap > 0) {
            int glo = 0, ghi = req_gap;
            cell_size = 1;
            gap = 0;
            while (glo <= ghi) {
                int gmid = glo + (ghi - glo) / 2;
                if (spiral_fits(1, gmid, shrink, count, avail_w, avail_h, scratch)) {
                    gap = gmid;
                    glo = gmid + 1;
                } else {
                    ghi = gmid - 1;
                }
            }
        }
    }

    int bx, by, bw, bh;
    place_spiral_rects(cell_size, gap, shrink, count, layout->rects, &bx, &by, &bw, &bh);

    int shift_x = (output_w - layout->rects[0].w) / 2 - layout->rects[0].x;
    int shift_y = top_margin + (avail_h - layout->rects[0].h) / 2 - layout->rects[0].y;
    for (int i = 0; i < count; i++) {
        layout->rects[i].x += shift_x;
        layout->rects[i].y += shift_y;
    }

    layout->cell_size = cell_size;
    layout->gap = gap;
    layout->bounds_x = bx + shift_x;
    layout->bounds_y = by + shift_y;
    layout->bounds_w = bw;
    layout->bounds_h = bh;
    layout->bounds_size = max_int(bw, bh);
}

void spiral_layout_ui(struct spiral_layout *layout, int count, int width, int height,
                      int fixed_cell_size, double cell_shrink, int fixed_gap) {
    int margin = min_int(48, height / 20);
    spiral_compute_layout(layout, count, width, height, margin, margin,
                          fixed_cell_size, cell_shrink, fixed_gap);
}

int spiral_hit_test(const struct spiral_layout *layout, double px, double py) {
    if (!layout) {
        return -1;
    }
    for (int i = 0; i < layout->cell_count; i++) {
        const struct spiral_rect *rc = &layout->rects[i];
        if (px >= rc->x && px < rc->x + rc->w &&
            py >= rc->y && py < rc->y + rc->h) {
            return i;
        }
    }
    return -1;
}

int spiral_move_rank(const struct spiral_layout *l, int count, int rank, int dr, int dc) {
    if (!l) return -1;
    int limit = min_int(count, l->cell_count);
    if (rank < 0 || rank >= limit) return -1;
    if (limit == 1 || (dr == 0 && dc == 0)) return rank;

    double len = hypot((double)dc, (double)dr);
    double vx = (double)dc / len;
    double vy = (double)dr / len;
    const struct spiral_rect *cur = &l->rects[rank];
    double cx = (double)cur->x + (double)cur->w * 0.5;
    double cy = (double)cur->y + (double)cur->h * 0.5;

    int best_cone = -1;
    double best_cone_cost = 1e30;
    int best_fwd = -1;
    double best_fwd_cost = 1e30;
    int best_wrap = -1;
    double best_wrap_cost = 1e30;

    for (int j = 0; j < limit; j++) {
        if (j == rank) continue;
        const struct spiral_rect *cand = &l->rects[j];
        double dx = ((double)cand->x + (double)cand->w * 0.5) - cx;
        double dy = ((double)cand->y + (double)cand->h * 0.5) - cy;
        double along = dx * vx + dy * vy;
        double perp = fabs(dx * (-vy) + dy * vx);

        if (along > 1.0) {
            double cost = along + perp * 2.2;
            if (perp <= along * 1.35 && cost < best_cone_cost) {
                best_cone_cost = cost;
                best_cone = j;
            }
            if (cost < best_fwd_cost) {
                best_fwd_cost = cost;
                best_fwd = j;
            }
        }
        double wrap_cost = along + perp * 1.1;
        if (wrap_cost < best_wrap_cost) {
            best_wrap_cost = wrap_cost;
            best_wrap = j;
        }
    }

    if (best_cone >= 0) return best_cone;
    if (best_fwd >= 0) return best_fwd;
    return best_wrap >= 0 ? best_wrap : rank;
}

int spiral_step_rank(int count, int rank, int step) {
    if (count <= 0) return -1;
    if (rank < 0 || rank >= count) rank = 0;
    int next = (rank + step) % count;
    if (next < 0) next += count;
    return next;
}

int spiral_row_edge_rank(const struct spiral_layout *l, int count, int rank, int dir) {
    if (!l) return -1;
    int limit = min_int(count, l->cell_count);
    if (rank < 0 || rank >= limit) return -1;

    const struct spiral_rect *cur = &l->rects[rank];
    double cx = (double)cur->x + (double)cur->w * 0.5;
    double cy = (double)cur->y + (double)cur->h * 0.5;
    double band = fmax(24.0, (double)cur->h * 0.78);

    int best = rank;
    double best_x = cx;
    for (int j = 0; j < limit; j++) {
        const struct spiral_rect *cand = &l->rects[j];
        double yj = (double)cand->y + (double)cand->h * 0.5;
        if (fabs(yj - cy) > band) continue;
        double xj = (double)cand->x + (double)cand->w * 0.5;
        if ((dir < 0 && xj < best_x) || (dir >= 0 && xj > best_x)) {
            best_x = xj;
            best = j;
        }
    }
    return best;
}

void spiral_popup_place(int ox, int oy, int ow, int oh, int cx, int cy, int ch,
                        int w, int h, int *x, int *y) {
    int px = cx, py = cy + ch;
    if (py + h > oy + oh && cy - h >= oy) py = cy - h;
    if (px + w > ox + ow) px = ox + ow - w;
    if (py + h > oy + oh) py = oy + oh - h;
    if (px < ox) px = ox;
    if (py < oy) py = oy;
    *x = px;
    *y = py;
}
