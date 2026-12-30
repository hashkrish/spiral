#include "spiral_switcher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int compare_entries(const void *a, const void *b) {
    const struct spiral_switcher_entry *x = a, *y = b;
    if (x->used != y->used) return x->used > y->used ? -1 : 1;
    return (x->seq > y->seq) - (x->seq < y->seq);
}

void spiral_switcher_sort(struct spiral_switcher_entry *entries, int count) {
    if (count > 1) qsort(entries, (size_t)count, sizeof(*entries), compare_entries);
}

int spiral_switcher_initial_rank(int count, bool current_shown, bool backward) {
    if (count <= 0 || (current_shown && count < 2)) return -1;
    if (backward) return count - 1;
    return current_shown ? 1 : 0;
}

int spiral_switcher_reselect(int found, int old_rank, int count) {
    if (count <= 0) return -1;
    if (found >= 0 && found < count) return found;
    if (old_rank < 0) return 0;
    return old_rank < count ? old_rank : count - 1;
}

/* One line, cut on a UTF-8 character boundary. */
static void copy_line(char *dst, size_t cap, const char *src) {
    size_t n = 0;
    while (src[n] && n + 1 < cap) {
        unsigned char c = (unsigned char)src[n];
        dst[n] = c < 32 || c == 127 ? ' ' : (char)c;
        n++;
    }
    if (src[n]) {
        while (n && ((unsigned char)src[n] & 0xc0) == 0x80) n--;
    }
    dst[n] = '\0';
}

void spiral_switcher_build_screen(const struct spiral_switcher_window *windows, int count,
                                  int selected_rank, bool active_is_keyboard,
                                  struct spiral_screen_spec *screen) {
    memset(screen, 0, sizeof(*screen));
    if (count > SPIRAL_MAX_CELLS) count = SPIRAL_MAX_CELLS;
    if (count < 0) count = 0;
    screen->tile_count = count;
    screen->selected_rank = selected_rank;
    screen->active_is_keyboard = active_is_keyboard;
    for (int i = 0; i < count; i++) {
        const struct spiral_switcher_window *w = &windows[i];
        struct spiral_tile_spec *t = &screen->tiles[i];
        const char *name = w->app_name[0] ? w->app_name : "Window";
        t->icon = DS_ICON_LAUNCHER;
        copy_line(t->title, sizeof(t->title), w->title[0] ? w->title : name);
        copy_line(t->subline, sizeof(t->subline), name);
        snprintf(t->icon_path, sizeof(t->icon_path), "%s", w->icon_path);
        t->meter = -1.0;
        t->has_dot = w->current;
        t->dot_ok = true;
    }
}
