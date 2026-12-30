#ifndef SPIRAL_LAYOUT_H
#define SPIRAL_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>

#define SPIRAL_MAX_CELLS 81
#define SPIRAL_CELL_SIZE_MIN 48
#define SPIRAL_CELL_SIZE_MAX 512
#define SPIRAL_CELL_SHRINK_MAX 0.10
#define SPIRAL_CELL_GAP_MAX 64

struct spiral_rect {
    int x;
    int y;
    int w;
    int h;
};

struct spiral_layout {
    int cell_count;     /* Active cells placed along the spiral equation */
    int output_w;
    int output_h;
    int bounds_x;       /* Left edge of spiral bounding box */
    int bounds_y;       /* Top edge of spiral bounding box */
    int bounds_w;       /* Bounding box width in pixels */
    int bounds_h;       /* Bounding box height in pixels */
    int bounds_size;    /* max(bounds_w, bounds_h) in pixels */
    int cell_size;      /* Center (rank 0) square cell side length */
    int gap;            /* Minimum gap between cells */
    struct spiral_rect rects[SPIRAL_MAX_CELLS]; /* rects[rank] -> screen rect */
};

/* Clamp max visible cells on the Home spiral to [1, SPIRAL_MAX_CELLS]. */
int spiral_normalize_max_cells(int count);

/* Step to next/previous capacity preset (9, 25, 49, 81). */
int spiral_step_max_cells(int current, int dir);

/* Normalize fixed cell size: 0 = auto, or clamped to [SPIRAL_CELL_SIZE_MIN, SPIRAL_CELL_SIZE_MAX]. */
int spiral_normalize_cell_size(int size);

/* Step to next/previous fixed cell size preset (0/Auto, 96, 128, 160, 192, 224, 256, 320). */
int spiral_next_cell_size_preset(int current, int dir);

/* Clamp per-step spiral shrink factor to [0.0, SPIRAL_CELL_SHRINK_MAX]. */
double spiral_normalize_cell_shrink(double shrink);

/* Normalize gap between cells: <0 = auto (-1), or clamped to [0, SPIRAL_CELL_GAP_MAX]. */
int spiral_normalize_cell_gap(int gap);

/* Compute screen pixel rects for `count` cells placed along the CCW Archimedean spiral
 * equation r(theta) = r1 + b * theta (x = cx + r*cos(theta), y = cy - r*sin(theta)).
 * fixed_cell_size == 0 auto-fits the viewport; >0 uses that fixed pixel size (capped to fit).
 * cell_shrink == 0 keeps cells uniform; >0 progressively shrinks each rank along the spiral.
 * fixed_gap < 0 uses auto gap; >=0 uses exact pixel gap (capped to fit viewport). */
void spiral_compute_layout(struct spiral_layout *layout, int count,
                           int output_w, int output_h, int top_margin, int bottom_margin,
                           int fixed_cell_size, double cell_shrink, int fixed_gap);

/* Center the spiral bounding box with equal top and bottom insets. */
void spiral_layout_ui(struct spiral_layout *layout, int count, int width, int height,
                      int fixed_cell_size, double cell_shrink, int fixed_gap);

/* Move spatially using actual spiral-placed cell centers, wrapping at outer edges. */
int spiral_move_rank(const struct spiral_layout *layout, int count, int rank, int dr, int dc);

/* Step forward (+1) or backward (-1) along spiral order with wraparound. */
int spiral_step_rank(int count, int rank, int step);

/* Return leftmost (dir < 0) or rightmost (dir >= 0) visible rank sharing the current row band. */
int spiral_row_edge_rank(const struct spiral_layout *layout, int count, int rank, int dir);

/* Return spiral rank at screen point (px, py), or -1 if outside any cell. */
int spiral_hit_test(const struct spiral_layout *layout, double px, double py);

/* Top-left of a w x h popup under a text cursor, flipped above it when there is
 * no room below, and kept inside the output box (ox, oy, ow, oh). */
void spiral_popup_place(int ox, int oy, int ow, int oh, int cx, int cy, int ch,
                        int w, int h, int *x, int *y);

#endif /* SPIRAL_LAYOUT_H */
