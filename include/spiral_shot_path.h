#ifndef SPIRAL_SHOT_PATH_H
#define SPIRAL_SHOT_PATH_H

#include <stdbool.h>
#include <stddef.h>

/* <pictures>/Screenshots. Pictures is env_dir, else XDG_PICTURES_DIR from the
 * user-dirs.dirs text, else <home>/Pictures. env_dir and user_dirs may be NULL. */
bool spiral_screenshot_dir(const char *home, const char *env_dir, const char *user_dirs,
                           char *out, size_t cap);

#endif
