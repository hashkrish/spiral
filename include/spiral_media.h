#ifndef SPIRAL_MEDIA_H
#define SPIRAL_MEDIA_H

#include <cairo/cairo.h>
#include <stdbool.h>
#include <sys/types.h>

enum spiral_media_kind { MEDIA_ICON, MEDIA_THUMB, MEDIA_WALLPAPER };
cairo_surface_t *spiral_media_get(const char *path, int w, int h, enum spiral_media_kind kind);
int spiral_media_worker(const char *path, int w, int h, int kind);
bool spiral_media_complete(pid_t pid, int status);
bool spiral_media_poll(void);
void spiral_media_clear(void);

#endif
