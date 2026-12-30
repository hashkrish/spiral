#ifndef SPIRAL_SWITCHER_H
#define SPIRAL_SWITCHER_H

#include "spiral_ds.h"
#include <stdint.h>

/* Pure logic of the Alt+Tab window switcher. */

#define SPIRAL_SWITCHER_DELAY_MS 120 /* a quick tap never draws the spiral */

/* `used` grows with each activation (0 = never), `seq` with each new window. */
struct spiral_switcher_entry {
    uint64_t used;
    uint64_t seq;
    void *window;
};

struct spiral_switcher_window {
    char title[SPIRAL_STR_MED];
    char app_name[SPIRAL_STR_SMALL];
    char icon_path[SPIRAL_STR_LONG];
    bool current;
};

/* Most recently used first; never-used windows follow in the order they appeared. */
void spiral_switcher_sort(struct spiral_switcher_entry *entries, int count);

/* Rank selected when the switcher opens, or -1 if it should not open.
 * current_shown: the rank 0 window is what the user is looking at. */
int spiral_switcher_initial_rank(int count, bool current_shown, bool backward);

/* Rank to select after windows changed. found = new rank of the old selection, or -1. */
int spiral_switcher_reselect(int found, int old_rank, int count);

void spiral_switcher_build_screen(const struct spiral_switcher_window *windows, int count,
                                  int selected_rank, bool active_is_keyboard,
                                  struct spiral_screen_spec *screen);

#endif /* SPIRAL_SWITCHER_H */
