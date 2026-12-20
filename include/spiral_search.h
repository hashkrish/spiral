#ifndef SPIRAL_SEARCH_H
#define SPIRAL_SEARCH_H

#include "spiral_apps.h"
#include "spiral_config.h"
#include "spiral_ds.h"
#include "spiral_layout.h"
#include "spiral_learner.h"
#include "spiral_settings.h"
#include <stdbool.h>
#include <stddef.h>

#define SPIRAL_SEARCH_MAX_RESULTS 24
#define SPIRAL_SEARCH_MAX_LINES   128
#define SPIRAL_SEARCH_MAX_FILES   128
#define SPIRAL_SEARCH_MAX_APPS    256

enum spiral_search_kind {
    USEARCH_HUB = 0,
    USEARCH_WIDGET,
    USEARCH_SETTING,
    USEARCH_APP,
    USEARCH_NOTE,
    USEARCH_BOOKMARK,
    USEARCH_FILE
};

struct spiral_search_item {
    enum spiral_search_kind kind;
    int value; /* widget_idx, setting_item_idx, app_idx, line_idx, or file_idx */
    bool is_dir;
    char title[SPIRAL_STR_SMALL];
    char subline[SPIRAL_STR_MED];
    char target[SPIRAL_STR_LONG]; /* cmd, url, path, or setting key */
    char thumb_path[SPIRAL_STR_LONG];
    char icon_path[SPIRAL_STR_LONG];
    char preview_text[192];
    char accent_hex[16];
    enum spiral_ds_icon icon;
    int score;
};

struct spiral_universal_search {
    bool active;
    bool typing;
    const struct spiral_learner *learner;
    char query[SPIRAL_STR_MED];
    size_t query_len;

    /* Cached sources refreshed once when opening '/' */
    struct spiral_desktop_entry apps[SPIRAL_SEARCH_MAX_APPS];
    size_t app_count;
    char notes[SPIRAL_SEARCH_MAX_LINES][SPIRAL_STR_MED];
    size_t note_count;
    char bookmarks[SPIRAL_SEARCH_MAX_LINES][SPIRAL_STR_MED];
    size_t bookmark_count;
    struct spiral_file_entry files[SPIRAL_SEARCH_MAX_FILES];
    size_t file_count;
    char files_home[SPIRAL_STR_LONG];

    /* Filtered results (cells[0] is always the center Search hub) */
    struct spiral_search_item cells[SPIRAL_MAX_CELLS];
    int cell_count;
    size_t total_matches;
    int selected_rank;
    bool active_is_keyboard;
    bool pointer_on_cell;

    struct spiral_layout layout;
};

void spiral_search_init(struct spiral_universal_search *us);
void spiral_search_set_learner(struct spiral_universal_search *us,
                               const struct spiral_learner *learner);
void spiral_search_refresh_sources(struct spiral_universal_search *us,
                                   const struct spiral_config *cfg);
void spiral_search_open(struct spiral_universal_search *us,
                        const struct spiral_config *cfg,
                        const struct spiral_settings *settings);
void spiral_search_close(struct spiral_universal_search *us);
void spiral_search_set_query(struct spiral_universal_search *us,
                             const struct spiral_config *cfg,
                             const struct spiral_settings *settings,
                             const char *query);
void spiral_search_append(struct spiral_universal_search *us,
                          const struct spiral_config *cfg,
                          const struct spiral_settings *settings,
                          const char *utf8);
void spiral_search_backspace(struct spiral_universal_search *us,
                             const struct spiral_config *cfg,
                             const struct spiral_settings *settings);
void spiral_search_compute_layout(struct spiral_universal_search *us,
                                  const struct spiral_config *cfg,
                                  int width, int height);
void spiral_search_build_screen(const struct spiral_universal_search *us,
                                struct spiral_screen_spec *out);

#endif /* SPIRAL_SEARCH_H */
