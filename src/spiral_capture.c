#include <wlr/types/wlr_export_dmabuf_v1.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/util/log.h>
#include <wlr/xwayland.h>
#include "spiral_capture.h"
#include "spiral_internal.h"
#include "spiral_shot_path.h"

#include <cairo.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* One screenshot is written at a time, off the event loop. */
struct shot_job {
    cairo_surface_t *surface;
    char path[1200];
    int done[2];
    bool ok;
    pthread_t thread;
    struct wl_event_source *source;
};

static struct wlr_ext_foreign_toplevel_list_v1 *toplevel_list;
static struct wl_listener new_window_source;
static struct shot_job *job;

static struct wlr_ext_foreign_toplevel_handle_v1_state window_state(struct spiral_toplevel *tl) {
    return (struct wlr_ext_foreign_toplevel_handle_v1_state){
        .title = spiral_tl_title(tl),
        .app_id = spiral_tl_app_id(tl),
    };
}

void spiral_capture_window_mapped(struct spiral_toplevel *tl) {
    if (!toplevel_list || tl->capture_handle) return;
    struct wlr_ext_foreign_toplevel_handle_v1_state state = window_state(tl);
    tl->capture_handle = wlr_ext_foreign_toplevel_handle_v1_create(toplevel_list, &state);
    if (tl->capture_handle) tl->capture_handle->data = tl;
}

static void drop_window_source(struct spiral_toplevel *tl) {
    if (!tl->capture_scene) return;
    wlr_scene_node_destroy(&tl->capture_scene->tree.node); /* stops its sessions */
    tl->capture_scene = NULL;
    tl->capture_source = NULL;
}

void spiral_capture_window_unmapped(struct spiral_toplevel *tl) {
    drop_window_source(tl);
    if (tl->capture_handle) wlr_ext_foreign_toplevel_handle_v1_destroy(tl->capture_handle);
    tl->capture_handle = NULL;
}

void spiral_capture_window_meta(struct spiral_toplevel *tl) {
    if (!tl->capture_handle) return;
    struct wlr_ext_foreign_toplevel_handle_v1_state state = window_state(tl);
    wlr_ext_foreign_toplevel_handle_v1_update_state(tl->capture_handle, &state);
}

void spiral_capture_drop_windows(struct spiral_server *server) {
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) drop_window_source(tl);
}

/* A source whose scene is destroyed at once: the client is told the session
 * stopped. Leaving the request unanswered would be a protocol error for it. */
static void refuse_request(struct spiral_server *server,
        struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request) {
    static const float black[4] = {0, 0, 0, 1};
    struct wlr_scene *scene = wlr_scene_create();
    if (!scene) return;
    wlr_scene_rect_create(&scene->tree, 1, 1, black);
    struct wlr_ext_image_capture_source_v1 *source =
        wlr_ext_image_capture_source_v1_create_with_scene_node(
            &scene->tree.node, server->event_loop, server->allocator, server->renderer);
    if (source) wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request, source);
    wlr_scene_node_destroy(&scene->tree.node);
}

/* Each captured window gets its own scene, so it is captured even while hidden
 * and never includes what is stacked over it. */
static void handle_new_window_source(struct wl_listener *listener, void *data) {
    struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request = data;
    struct spiral_toplevel *tl = request->toplevel_handle->data;
    if (!tl) return;
    struct spiral_server *server = tl->server;
    /* Window contents would bypass the lock screen. */
    if (server->locked) {
        refuse_request(server, request);
        return;
    }
    if (!tl->capture_source) {
        drop_window_source(tl);
        tl->capture_scene = wlr_scene_create();
        if (!tl->capture_scene) return;
        tl->capture_scene->restack_xwayland_surfaces = false;
        struct wlr_scene_tree *tree = tl->xsurface
            ? wlr_scene_subsurface_tree_create(&tl->capture_scene->tree, tl->xsurface->surface)
            : wlr_scene_xdg_surface_create(&tl->capture_scene->tree, tl->xdg_toplevel->base);
        if (tree) {
            tl->capture_source = wlr_ext_image_capture_source_v1_create_with_scene_node(
                &tl->capture_scene->tree.node, server->event_loop,
                server->allocator, server->renderer);
        }
        if (!tl->capture_source) {
            drop_window_source(tl);
            return;
        }
    }
    wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request, tl->capture_source);
}

int spiral_capture_init(struct spiral_server *server) {
    struct wl_display *display = server->wl_display;
    if (!wlr_screencopy_manager_v1_create(display) ||
        !wlr_export_dmabuf_manager_v1_create(display) ||
        !wlr_ext_image_copy_capture_manager_v1_create(display, 1) ||
        !wlr_ext_output_image_capture_source_manager_v1_create(display, 1)) return -1;
    toplevel_list = wlr_ext_foreign_toplevel_list_v1_create(display, 1);
    struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *mgr =
        wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(display, 1);
    if (!toplevel_list || !mgr) return -1;
    new_window_source.notify = handle_new_window_source;
    wl_signal_add(&mgr->events.new_request, &new_window_source);
    return 0;
}

static void end_job(void) {
    pthread_join(job->thread, NULL);
    if (job->source) wl_event_source_remove(job->source);
    close(job->done[0]);
    close(job->done[1]);
    cairo_surface_destroy(job->surface);
    free(job);
    job = NULL;
}

void spiral_capture_finish(struct spiral_server *server) {
    (void)server;
    if (job) end_job();
    if (toplevel_list) wl_list_remove(&new_window_source.link);
    toplevel_list = NULL;
}

static bool read_texture(struct wlr_texture *texture, uint32_t *pixels) {
    struct wlr_texture_read_pixels_options opts = {
        .data = pixels,
        .format = DRM_FORMAT_XRGB8888,
        .stride = texture->width * 4,
    };
    if (wlr_texture_read_pixels(texture, &opts)) return true;
    opts.format = DRM_FORMAT_XBGR8888;
    if (!wlr_texture_read_pixels(texture, &opts)) return false;
    for (size_t i = 0; i < (size_t)texture->width * texture->height; i++) {
        uint32_t p = pixels[i];
        pixels[i] = (p & 0xff00ff00) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
    }
    return true;
}

/* Render what an output would show now and paint it at (x, y), stretched to
 * zoom times its own pixel size. */
static bool paint_output(struct spiral_server *server, struct spiral_output *out,
                         cairo_t *cr, int x, int y, double zoom) {
    struct wlr_output_state state;
    wlr_output_state_init(&state);
    struct wlr_texture *texture = NULL;
    uint32_t *pixels = NULL;
    bool ok = false;
    if (wlr_scene_output_build_state(out->scene_output, &state, NULL) && state.buffer)
        texture = wlr_texture_from_buffer(server->renderer, state.buffer);
    if (texture) pixels = malloc((size_t)texture->width * texture->height * 4);
    if (pixels && read_texture(texture, pixels)) {
        cairo_surface_t *image = cairo_image_surface_create_for_data(
            (unsigned char *)pixels, CAIRO_FORMAT_RGB24, texture->width, texture->height,
            texture->width * 4);
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, zoom, zoom);
        cairo_set_source_surface(cr, image, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_surface_destroy(image);
        ok = true;
    }
    free(pixels);
    if (texture) wlr_texture_destroy(texture);
    wlr_output_state_finish(&state);
    return ok;
}

/* All outputs as laid out, at the largest scale, so that one is copied 1:1. */
static cairo_surface_t *grab_screen(struct spiral_server *server) {
    struct wlr_box bounds, box;
    wlr_output_layout_get_box(server->output_layout, NULL, &bounds);
    double scale = 0.0;
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) {
        if (out->wlr_output->scale > scale) scale = out->wlr_output->scale;
    }
    if (wlr_box_empty(&bounds) || scale <= 0.0) return NULL;
    int width = 0, height = 0;
    wl_list_for_each(out, &server->outputs, link) {
        wlr_output_layout_get_box(server->output_layout, out->wlr_output, &box);
        double zoom = scale / out->wlr_output->scale;
        int right = (int)lround((box.x - bounds.x) * scale + out->wlr_output->width * zoom);
        int bottom = (int)lround((box.y - bounds.y) * scale + out->wlr_output->height * zoom);
        if (right > width) width = right;
        if (bottom > height) height = bottom;
    }
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
    cairo_t *cr = cairo_create(surface);
    bool any = false;
    spiral_render_buffers_if_dirty(server);
    wl_list_for_each(out, &server->outputs, link) {
        wlr_output_layout_get_box(server->output_layout, out->wlr_output, &box);
        if (wlr_box_empty(&box)) continue;
        any |= paint_output(server, out, cr, (int)lround((box.x - bounds.x) * scale),
                            (int)lround((box.y - bounds.y) * scale),
                            scale / out->wlr_output->scale);
    }
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    if (!any || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return NULL;
    }
    return surface;
}

static void *write_png(void *data) {
    struct shot_job *j = data;
    char tmp[sizeof(j->path) + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", j->path);
    j->ok = cairo_surface_write_to_png(j->surface, tmp) == CAIRO_STATUS_SUCCESS &&
            rename(tmp, j->path) == 0;
    if (!j->ok) unlink(tmp);
    char byte = 0;
    while (write(j->done[1], &byte, 1) < 0 && errno == EINTR) {}
    return NULL;
}

static int handle_job_done(int fd, uint32_t mask, void *data) {
    (void)fd;
    (void)mask;
    struct spiral_server *server = data;
    pthread_join(job->thread, NULL);
    wl_event_source_remove(job->source);
    if (job->ok) spiral_toast_message(server, "Screenshot saved", job->path, false);
    else spiral_toast_message(server, "Screenshot failed", job->path, true);
    close(job->done[0]);
    close(job->done[1]);
    cairo_surface_destroy(job->surface);
    free(job);
    job = NULL;
    return 0;
}

static void make_dirs(char *path) {
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        mkdir(path, 0755);
        *p = '/';
    }
    mkdir(path, 0755);
}

/* A new timestamped file name; the directory is created if needed. */
static bool screenshot_path(char *out, size_t cap) {
    const char *home = getenv("HOME"), *config = getenv("XDG_CONFIG_HOME");
    char file[1024], text[4096] = "";
    if (config && config[0] == '/') snprintf(file, sizeof(file), "%s/user-dirs.dirs", config);
    else snprintf(file, sizeof(file), "%s/.config/user-dirs.dirs", home ? home : "");
    FILE *f = fopen(file, "r");
    if (f) {
        size_t n = fread(text, 1, sizeof(text) - 1, f);
        text[n] = '\0';
        fclose(f);
    }
    char dir[1100], stamp[32];
    if (!spiral_screenshot_dir(home, getenv("XDG_PICTURES_DIR"), text, dir, sizeof(dir))) return false;
    make_dirs(dir);
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &tm_now);
    snprintf(out, cap, "%s/Screenshot_%s.png", dir, stamp);
    for (int i = 2; access(out, F_OK) == 0 && i < 100; i++) {
        snprintf(out, cap, "%s/Screenshot_%s_%d.png", dir, stamp, i);
    }
    return true;
}

void spiral_capture_screenshot(struct spiral_server *server) {
    if (server->locked || job) return;
    struct shot_job *j = calloc(1, sizeof(*j));
    if (!j) return;
    if (screenshot_path(j->path, sizeof(j->path))) j->surface = grab_screen(server);
    if (!j->surface || pipe(j->done)) goto fail;
    fcntl(j->done[0], F_SETFD, FD_CLOEXEC);
    fcntl(j->done[1], F_SETFD, FD_CLOEXEC);
    j->source = wl_event_loop_add_fd(server->event_loop, j->done[0], WL_EVENT_READABLE,
                                     handle_job_done, server);
    /* Signals stay with the event loop thread. */
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    int rc = j->source ? pthread_create(&j->thread, NULL, write_png, j) : -1;
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    if (rc == 0) {
        job = j;
        return;
    }
    if (j->source) wl_event_source_remove(j->source);
    close(j->done[0]);
    close(j->done[1]);
fail:
    wlr_log(WLR_ERROR, "Screenshot failed");
    if (j->surface) cairo_surface_destroy(j->surface);
    free(j);
    spiral_toast_message(server, "Screenshot failed", "Could not capture the screen.", true);
}
