#include "spiral_media.h"
#include "spiral_ui.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Exercise the same async worker dispatch as the compositor. */
int main(int argc, char **argv) {
    if (argc == 6 && !strcmp(argv[1], "--media-worker"))
        return spiral_media_worker(argv[2], atoi(argv[3]), atoi(argv[4]), atoi(argv[5]));
    assert(argc == 2);
    assert(!spiral_media_get(argv[1], 20000, 64, MEDIA_ICON));
    assert(!spiral_media_get(argv[1], 64, 64, MEDIA_ICON));
    assert(!spiral_media_get(argv[1], 128, 128, MEDIA_THUMB));
    assert(spiral_media_poll());
    for (int i = 0; i < 2; i++) {
        int status;
        pid_t pid = wait(&status);
        assert(pid > 0 && spiral_media_complete(pid, status));
    }
    assert(!spiral_media_poll());
    cairo_surface_t *icon = spiral_media_get(argv[1], 64, 64, MEDIA_ICON);
    cairo_surface_t *thumb = spiral_media_get(argv[1], 128, 128, MEDIA_THUMB);
    assert(icon && cairo_image_surface_get_width(icon) == 64);
    assert(thumb && cairo_image_surface_get_height(thumb) == 128);
    spiral_ui_clear_wallpaper_cache();
    return 0;
}
