#ifndef SPIRAL_APPS_H
#define SPIRAL_APPS_H

#include "spiral_config.h"
#include "spiral_ds.h"
#include "spiral_layout.h"
#include "spiral_widgets.h"
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define SPIRAL_APP_MAX_LINES 128
#define SPIRAL_APP_MAX_FILES 256
#define SPIRAL_APP_MAX_DESKTOP 256

enum spiral_app_kind {
    SPIRAL_APP_NONE = 0,
    SPIRAL_APP_CLOCK,
    SPIRAL_APP_SYSTEM,
    SPIRAL_APP_NOTES,
    SPIRAL_APP_MEDIA,
    SPIRAL_APP_NETWORK,
    SPIRAL_APP_FILES,
    SPIRAL_APP_LAUNCHER,
    SPIRAL_APP_WEATHER,
    SPIRAL_APP_WEB,
    SPIRAL_APP_NOTIFICATIONS
};

enum spiral_app_result_flags {
    APP_RES_NONE           = 0,
    APP_RES_CLOSE          = 1 << 0,
    APP_RES_EXEC           = 1 << 1,
    APP_RES_CONFIG_CHANGED = 1 << 2,
    APP_RES_REFRESH_SYS    = 1 << 3,
    APP_RES_OPEN           = 1 << 4,
    APP_RES_LOCK           = 1 << 5,
    APP_RES_NOTIFY         = 1 << 6,
    APP_RES_SUSPEND        = 1 << 7,
    APP_RES_REBOOT         = 1 << 8,
    APP_RES_POWEROFF       = 1 << 9
};

struct spiral_app_result {
    unsigned flags;
    char exec_cmd[SPIRAL_STR_LONG];
    char app_name[SPIRAL_STR_SMALL];
};

enum spiral_app_cell_kind {
    ACELL_HUB = 0,
    ACELL_INFO,
    ACELL_ACTION,
    ACELL_NOTE,
    ACELL_BOOKMARK,
    ACELL_FILE,
    ACELL_DESKTOP,
    ACELL_NOTIFICATION,
    ACELL_NOTIFY_ACTION  /* value: action index, -1 = default */
};

struct spiral_app_cell {
    enum spiral_app_cell_kind kind;
    int value;
    struct spiral_tile_spec spec;
};

struct spiral_file_entry {
    char name[SPIRAL_STR_MED];
    bool is_dir;
};

struct spiral_desktop_entry {
    char desktop_id[SPIRAL_STR_SMALL];
    char wm_class[SPIRAL_STR_SMALL];
    char name[SPIRAL_STR_SMALL];
    char icon[SPIRAL_STR_SMALL];
    char exec[SPIRAL_STR_LONG];
};

enum spiral_app_input_mode {
    AINPUT_NONE = 0,
    AINPUT_SEARCH,
    AINPUT_ADD_NOTE,
    AINPUT_EDIT_NOTE,
    AINPUT_ADD_BOOKMARK,
    AINPUT_WEATHER_LOCATION,
    AINPUT_WEATHER_NOTE
};

struct spiral_app_state {
    enum spiral_app_kind kind;
    struct spiral_layout layout;
    struct spiral_app_cell cells[SPIRAL_MAX_CELLS];
    int cell_count;
    size_t match_count;

    int selected_rank;
    bool pointer_on_cell;
    bool active_is_keyboard;

    enum spiral_app_input_mode input_mode;
    int input_target;
    char search_query[SPIRAL_STR_MED];
    size_t search_len;
    char input_buf[SPIRAL_STR_LONG];
    size_t input_len;

    char status_msg[SPIRAL_STR_MED];
    bool status_is_error;

    /* Restart and Shut down wait for a second activation */
    int confirm_action;
    time_t confirm_until;

    /* Clock stopwatch */
    bool sw_running;
    time_t sw_start;
    double sw_elapsed;

    /* Notes & Bookmarks */
    char lines[SPIRAL_APP_MAX_LINES][SPIRAL_STR_MED];
    size_t line_count;

    /* Files */
    char files_home[SPIRAL_STR_LONG];
    char files_cwd[SPIRAL_STR_LONG];
    bool files_show_hidden;
    bool files_pick_wallpaper;
    struct spiral_file_entry files[SPIRAL_APP_MAX_FILES];
    size_t file_count;

    /* Desktop app launcher */
    struct spiral_desktop_entry apps[SPIRAL_APP_MAX_DESKTOP];
    size_t app_count;

    /* Notification being read in the Notifications app; 0 = the list */
    uint32_t notify_detail;

    /* Cached DNS / kernel / uptime strings */
    char sys_uptime[SPIRAL_STR_SMALL];
    char sys_kernel[SPIRAL_STR_SMALL];
    char sys_host[SPIRAL_STR_SMALL];
    double disk_pct;
    double disk_free_gb;
    char net_dns[64];
};

enum spiral_app_kind spiral_app_kind_for_widget(enum spiral_widget_kind kind);
enum spiral_app_kind spiral_app_kind_from_name(const char *name);
const char *spiral_app_kind_name(enum spiral_app_kind kind);

void spiral_apps_open(struct spiral_app_state *app,
                      enum spiral_app_kind kind,
                      const struct spiral_config *cfg,
                      const struct spiral_widget_store *store);
void spiral_apps_open_wallpaper_picker(struct spiral_app_state *app,
                                       const struct spiral_config *cfg,
                                       const struct spiral_widget_store *store);
void spiral_apps_close(struct spiral_app_state *app);
/* Open one notification's detail view in an app already showing Notifications. */
void spiral_apps_show_notification(struct spiral_app_state *app,
                                   const struct spiral_config *cfg,
                                   const struct spiral_widget_store *store,
                                   uint32_t id);
void spiral_apps_refresh(struct spiral_app_state *app,
                         const struct spiral_config *cfg,
                         const struct spiral_widget_store *store);
void spiral_apps_compute_layout(struct spiral_app_state *app,
                                const struct spiral_config *cfg,
                                int width, int height);
void spiral_apps_build_screen(const struct spiral_app_state *app,
                              struct spiral_screen_spec *out);

void spiral_apps_begin_search(struct spiral_app_state *app);
void spiral_apps_clear_search(struct spiral_app_state *app,
                              const struct spiral_config *cfg,
                              const struct spiral_widget_store *store);
void spiral_apps_input_append(struct spiral_app_state *app,
                              const struct spiral_config *cfg,
                              const struct spiral_widget_store *store,
                              const char *utf8);
void spiral_apps_input_backspace(struct spiral_app_state *app,
                                 const struct spiral_config *cfg,
                                 const struct spiral_widget_store *store);
void spiral_apps_cancel_input(struct spiral_app_state *app);
struct spiral_app_result spiral_apps_commit_input(struct spiral_app_state *app,
                                                  struct spiral_config *cfg,
                                                  const struct spiral_widget_store *store);

struct spiral_app_result spiral_apps_back(struct spiral_app_state *app,
                                          const struct spiral_config *cfg,
                                          const struct spiral_widget_store *store);
struct spiral_app_result spiral_apps_activate_rank(struct spiral_app_state *app,
                                                   struct spiral_config *cfg,
                                                   const struct spiral_widget_store *store,
                                                   int rank);
/* Secondary action (right/middle click or +/- or d): toggle done on notes, delete, etc. */
struct spiral_app_result spiral_apps_secondary_rank(struct spiral_app_state *app,
                                                    struct spiral_config *cfg,
                                                    const struct spiral_widget_store *store,
                                                    int rank,
                                                    bool remove_action);

/* Exported for testing & reuse. */
bool spiral_parse_argv(char *command, char **argv, size_t capacity);
void spiral_shell_quote(const char *in, char *out, size_t cap);
bool spiral_is_image_file(const char *name);
bool spiral_is_video_file(const char *name);
bool spiral_read_text_preview(const char *path, char *out, size_t cap);
bool spiral_resolve_app_icon(const char *icon_name, char *out, size_t cap);
size_t spiral_desktop_scan(struct spiral_desktop_entry *out, size_t max_entries);
const struct spiral_desktop_entry *spiral_desktop_find_for_usage(
    const struct spiral_desktop_entry *entries, size_t count,
    const char *app_id, const char *exec_cmd, const char *title);

#endif /* SPIRAL_APPS_H */
