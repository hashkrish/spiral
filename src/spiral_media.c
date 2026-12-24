#define _GNU_SOURCE
#include "spiral_media.h"
#include "spiral_apps.h"
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef SPIRAL_HAVE_GDK_PIXBUF
#include <gdk-pixbuf/gdk-pixbuf.h>
#endif

static bool valid_size(int w, int h) {
    return w > 0 && h > 0 && w <= 16384 && h <= 16384 && (int64_t)w * h <= 33554432;
}

static cairo_surface_t *load_raw_image_surface(const char *path) {
#ifdef SPIRAL_HAVE_GDK_PIXBUF
    int width, height;
    if (!gdk_pixbuf_get_file_info(path, &width, &height) || !valid_size(width, height)) return NULL;
    GError *err = NULL;
    GdkPixbuf *pix = gdk_pixbuf_new_from_file(path, &err);
    if (!pix) {
        if (err) g_error_free(err);
        return NULL;
    }
    int iw = gdk_pixbuf_get_width(pix);
    int ih = gdk_pixbuf_get_height(pix);
    int n_ch = gdk_pixbuf_get_n_channels(pix);
    int rowstride = gdk_pixbuf_get_rowstride(pix);
    const guchar *pixels = gdk_pixbuf_read_pixels(pix);
    if (!valid_size(iw, ih) || !pixels || (n_ch != 3 && n_ch != 4)) {
        g_object_unref(pix);
        return NULL;
    }
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw, ih);
    unsigned char *dst = cairo_image_surface_get_data(surf);
    if (!dst) {
        g_object_unref(pix);
        cairo_surface_destroy(surf);
        return NULL;
    }
    int dst_stride = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < ih; y++) {
        const guchar *sr = pixels + (size_t)y * (size_t)rowstride;
        uint32_t *dr = (uint32_t *)(dst + (size_t)y * (size_t)dst_stride);
        for (int x = 0; x < iw; x++) {
            uint32_t r = sr[x * n_ch + 0];
            uint32_t g = sr[x * n_ch + 1];
            uint32_t b = sr[x * n_ch + 2];
            uint32_t a = (n_ch == 4) ? sr[x * n_ch + 3] : 255u;
            if (a < 255u) {
                r = (r * a) / 255u;
                g = (g * a) / 255u;
                b = (b * a) / 255u;
            }
            dr[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(surf);
    g_object_unref(pix);
    return surf;
#else
    cairo_surface_t *surf = cairo_image_surface_create_from_png(path);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return NULL;
    }
    return surf;
#endif
}

static cairo_surface_t *scale_surface(cairo_surface_t *src, int dst_w, int dst_h, bool contain) {
    int iw = cairo_image_surface_get_width(src);
    int ih = cairo_image_surface_get_height(src);
    if (!valid_size(iw, ih) || dst_w <= 0 || dst_h <= 0) return NULL;
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dst_w, dst_h);
    cairo_t *cr = cairo_create(out);
    double sx = (double)dst_w / (double)iw;
    double sy = (double)dst_h / (double)ih;
    double scale = (contain ? sx < sy : sx > sy) ? sx : sy;
    double ox = ((double)dst_w - (double)iw * scale) * 0.5;
    double oy = ((double)dst_h - (double)ih * scale) * 0.5;
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(out);
    return out;
}

/* Decode in a fresh process. Only bounded raw ARGB pixels cross back on fd 3. */
static bool set_limit(int resource, rlim_t value) {
    struct rlimit limit = {value, value};
    return setrlimit(resource, &limit) == 0;
}

static cairo_surface_t *video_frame(const char *path) {
    int fd = memfd_create("spiral-frame", 0);
    if (fd < 0) return NULL;
    char file[64];
    snprintf(file, sizeof(file), "/proc/self/fd/%d", fd);
    pid_t pid = fork();
    if (pid == 0) {
        close(3);
        execlp("ffmpegthumbnailer", "ffmpegthumbnailer", "-i", path,
               "-o", file, "-c", "png", "-s", "256", (char *)NULL);
        _exit(127);
    }
    int status;
    cairo_surface_t *frame = NULL;
    if (pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status))
        frame = cairo_image_surface_create_from_png(file);
    close(fd);
    return frame;
}

int spiral_media_worker(const char *path, int w, int h, int kind) {
    if (!valid_size(w, h) || !set_limit(RLIMIT_AS, 768UL << 20) ||
        !set_limit(RLIMIT_CPU, 3) || !set_limit(RLIMIT_FSIZE, 128UL << 20) ||
        !set_limit(RLIMIT_CORE, 0)) return 1;
    cairo_surface_t *raw = kind == MEDIA_THUMB && spiral_is_video_file(path)
        ? video_frame(path) : load_raw_image_surface(path);
    if (!raw) return 1;
    cairo_surface_t *out = scale_surface(raw, w, h, kind == MEDIA_ICON);
    cairo_surface_destroy(raw);
    if (!out || cairo_surface_status(out) != CAIRO_STATUS_SUCCESS) return 1;
    ssize_t size = (ssize_t)w * h * 4;
    bool ok = pwrite(3, cairo_image_surface_get_data(out), size, 0) == size;
    cairo_surface_destroy(out);
    return ok ? 0 : 1;
}

struct entry {
    char path[SPIRAL_STR_LONG];
    struct timespec mtime;
    off_t size;
    int w, h;
    enum spiral_media_kind kind;
    uint64_t used;
    bool queued;
    cairo_surface_t *surface;
};

/* Reserve slot zero for the large wallpaper. */
#define CACHE_SIZE (2 * SPIRAL_MAX_CELLS + 1)
#define WORKERS 2
static struct entry cache[CACHE_SIZE];
static uint64_t stamp;
static struct job {
    pid_t pid;
    int fd;
    struct entry *entry;
    time_t deadline;
} jobs[WORKERS];

static time_t now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

static void discard(struct entry *e) {
    for (int i = 0; i < WORKERS; i++) {
        if (jobs[i].entry == e) {
            kill(-jobs[i].pid, SIGKILL);
            jobs[i].entry = NULL;
        }
    }
    if (e->surface) cairo_surface_destroy(e->surface);
    *e = (struct entry){0};
}

cairo_surface_t *spiral_media_get(const char *path, int w, int h, enum spiral_media_kind kind) {
    if (!path || !*path || !valid_size(w, h)) return NULL;
    char full[SPIRAL_STR_LONG];
    spiral_expand_path(path, full, sizeof(full));
    struct stat st;
    if (stat(full, &st) || !S_ISREG(st.st_mode)) return NULL;
    int start = kind == MEDIA_WALLPAPER ? 0 : 1;
    int end = kind == MEDIA_WALLPAPER ? 1 : CACHE_SIZE;
    struct entry *slot = &cache[start];
    for (int i = start; i < end; i++) {
        struct entry *e = &cache[i];
        if (e->kind == kind && e->w == w && e->h == h && e->size == st.st_size &&
            e->mtime.tv_sec == st.st_mtim.tv_sec && e->mtime.tv_nsec == st.st_mtim.tv_nsec &&
            !strcmp(e->path, full)) {
            e->used = ++stamp;
            return e->surface;
        }
        if (e->used < slot->used) slot = e;
    }
    discard(slot);
    *slot = (struct entry){.mtime = st.st_mtim, .size = st.st_size, .w = w, .h = h,
                           .kind = kind, .used = ++stamp, .queued = true};
    snprintf(slot->path, sizeof(slot->path), "%s", full);
    return NULL;
}

static void start_job(struct job *job, struct entry *e) {
    e->queued = false;
    int fd = memfd_create("spiral-pixels", MFD_CLOEXEC);
    if (fd < 0) return;
    char width[16], height[16], kind[16];
    snprintf(width, sizeof(width), "%d", e->w);
    snprintf(height, sizeof(height), "%d", e->h);
    snprintf(kind, sizeof(kind), "%d", e->kind);
    char *argv[] = {"spiral", "--media-worker", e->path, width, height, kind, NULL};
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    pid_t pid;
    if (!posix_spawnattr_init(&attr)) {
        if (!posix_spawn_file_actions_init(&actions)) {
            if (!posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID) &&
                !posix_spawn_file_actions_adddup2(&actions, fd, 3) &&
                !posix_spawn_file_actions_addclosefrom_np(&actions, 4) &&
                !posix_spawn(&pid, "/proc/self/exe", &actions, &attr, argv, environ)) {
                *job = (struct job){pid, fd, e, now() + 5};
                fd = -1;
            }
            posix_spawn_file_actions_destroy(&actions);
        }
        posix_spawnattr_destroy(&attr);
    }
    if (fd >= 0) close(fd);
}

bool spiral_media_complete(pid_t pid, int status) {
    for (int i = 0; i < WORKERS; i++) {
        struct job *job = &jobs[i];
        if (job->pid != pid) continue;
        struct entry *e = job->entry;
        if (e && WIFEXITED(status) && !WEXITSTATUS(status)) {
            cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, e->w, e->h);
            ssize_t size = (ssize_t)e->w * e->h * 4;
            if (cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS &&
                pread(job->fd, cairo_image_surface_get_data(surf), size, 0) == size) {
                cairo_surface_mark_dirty(surf);
                e->surface = surf;
            } else {
                cairo_surface_destroy(surf);
            }
        }
        close(job->fd);
        *job = (struct job){0};
        return e && e->surface;
    }
    return false;
}

bool spiral_media_poll(void) {
    bool busy = false;
    for (int i = 0; i < WORKERS; i++) {
        struct job *job = &jobs[i];
        if (job->pid) {
            if (now() >= job->deadline) kill(-job->pid, SIGKILL);
            busy = true;
            continue;
        }
        struct entry *next = NULL;
        for (int j = 0; j < CACHE_SIZE; j++) {
            struct entry *e = &cache[j];
            if (e->queued && (!next || e->used > next->used)) next = e;
        }
        if (next) {
            start_job(job, next);
            busy = true;
        }
    }
    return busy;
}

void spiral_media_clear(void) {
    for (int j = 0; j < CACHE_SIZE; j++) discard(&cache[j]);
    for (int i = 0; i < WORKERS; i++) {
        if (!jobs[i].pid) continue;
        close(jobs[i].fd);
        jobs[i] = (struct job){0};
    }
}
