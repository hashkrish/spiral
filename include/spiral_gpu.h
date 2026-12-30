#ifndef SPIRAL_GPU_H
#define SPIRAL_GPU_H

#include "spiral_compositor.h"

/* Rebuild the renderer after a GPU reset. */
void spiral_gpu_init(struct spiral_server *server, struct wlr_compositor *compositor);
void spiral_gpu_finish(struct spiral_server *server);

#endif
