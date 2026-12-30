#ifndef SPIRAL_CAPTURE_H
#define SPIRAL_CAPTURE_H

#include "spiral_compositor.h"

/* Screen and window capture protocols, and the built-in screenshot. */
int spiral_capture_init(struct spiral_server *server);
void spiral_capture_finish(struct spiral_server *server);

/* Toplevel handles follow mapped windows. */
void spiral_capture_window_mapped(struct spiral_toplevel *tl);
void spiral_capture_window_unmapped(struct spiral_toplevel *tl);
void spiral_capture_window_meta(struct spiral_toplevel *tl);

/* Stop every window capture (screen lock, renderer change). */
void spiral_capture_drop_windows(struct spiral_server *server);

/* Save a PNG of all outputs; refused while locked. */
void spiral_capture_screenshot(struct spiral_server *server);

#endif
