#include "spiral_shot_path.h"

#include <stdio.h>
#include <string.h>

/* Lines look like XDG_PICTURES_DIR="$HOME/Pictures"; the last one wins. */
static void from_user_dirs(const char *text, const char *home, char *out, size_t cap) {
    static const char key[] = "XDG_PICTURES_DIR=\"";
    for (const char *line = text; line; line = strchr(line, '\n')) {
        while (*line == '\n' || *line == ' ' || *line == '\t') line++;
        if (strncmp(line, key, sizeof(key) - 1)) continue;
        const char *value = line + sizeof(key) - 1;
        size_t len = strcspn(value, "\"\n");
        if (value[len] != '"') continue;
        const char *prefix = "";
        if (len >= 5 && !strncmp(value, "$HOME", 5)) {
            prefix = home;
            value += 5;
            len -= 5;
        }
        if (!prefix[0] && value[0] != '/') continue;
        /* "$HOME/" means the directory is disabled. */
        if (prefix[0] && strspn(value, "/") >= len) continue;
        snprintf(out, cap, "%s%.*s", prefix, (int)len, value);
    }
}

bool spiral_screenshot_dir(const char *home, const char *env_dir, const char *user_dirs,
                           char *out, size_t cap) {
    char pictures[1024] = "";
    if (env_dir && env_dir[0] == '/') snprintf(pictures, sizeof(pictures), "%s", env_dir);
    else if (user_dirs && home) from_user_dirs(user_dirs, home, pictures, sizeof(pictures));
    if (!pictures[0]) {
        if (!home || home[0] != '/') return false;
        snprintf(pictures, sizeof(pictures), "%s/Pictures", home);
    }
    int n = snprintf(out, cap, "%s/Screenshots", pictures);
    return n > 0 && (size_t)n < cap;
}
