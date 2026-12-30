#include "spiral_osd.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

enum spiral_media_key spiral_media_key_for_sym(uint32_t keysym) {
    switch (keysym) {
    case XKB_KEY_XF86AudioRaiseVolume:  return MKEY_VOL_UP;
    case XKB_KEY_XF86AudioLowerVolume:  return MKEY_VOL_DOWN;
    case XKB_KEY_XF86AudioMute:         return MKEY_MUTE;
    case XKB_KEY_XF86AudioMicMute:      return MKEY_MIC_MUTE;
    case XKB_KEY_XF86AudioPlay:         return MKEY_PLAY;
    case XKB_KEY_XF86AudioPause:        return MKEY_PAUSE;
    case XKB_KEY_XF86AudioNext:         return MKEY_NEXT;
    case XKB_KEY_XF86AudioPrev:         return MKEY_PREV;
    case XKB_KEY_XF86AudioStop:         return MKEY_STOP;
    case XKB_KEY_XF86MonBrightnessUp:   return MKEY_BRIGHT_UP;
    case XKB_KEY_XF86MonBrightnessDown: return MKEY_BRIGHT_DOWN;
    default:                            return MKEY_NONE;
    }
}

bool spiral_media_key_allowed_locked(enum spiral_media_key key) {
    switch (key) {
    case MKEY_VOL_UP:
    case MKEY_VOL_DOWN:
    case MKEY_MUTE:
    case MKEY_PLAY:
    case MKEY_PAUSE:
    case MKEY_BRIGHT_UP:
    case MKEY_BRIGHT_DOWN:
        return true;
    default:
        return false;
    }
}

bool spiral_media_key_repeats(enum spiral_media_key key) {
    return key == MKEY_VOL_UP || key == MKEY_VOL_DOWN ||
           key == MKEY_BRIGHT_UP || key == MKEY_BRIGHT_DOWN;
}

bool spiral_parse_volume(const char *text, int *percent, bool *muted) {
    const char *p = text ? strstr(text, "Volume:") : NULL;
    if (!p) return false;
    /* Not sscanf("%lf"): wpctl prints a '.', whatever the locale. */
    p += strlen("Volume:");
    while (*p == ' ') p++;
    if (*p < '0' || *p > '9') return false;
    double v = 0.0, place = 1.0;
    bool frac = false;
    for (; (*p >= '0' && *p <= '9') || *p == '.' || *p == ','; p++) {
        if (*p == '.' || *p == ',') {
            frac = true;
        } else if (frac) {
            place /= 10.0;
            v += (*p - '0') * place;
        } else {
            v = v * 10.0 + (*p - '0');
        }
    }
    *percent = (int)lround(v * 100.0);
    *muted = strstr(p, "[MUTED]") != NULL;
    return true;
}

long spiral_brightness_step(long current, long max, int dir) {
    if (max <= 0) return 0;
    long step = (max * 5 + 50) / 100;
    if (step < 1) step = 1;
    long min = max / 100;
    if (min < 1) min = 1;
    long next = current + (dir >= 0 ? step : -step);
    if (next < min) next = min;
    return next > max ? max : next;
}

static bool read_line(const char *root, const char *name, const char *file,
                      char *out, size_t cap) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s/%s", root, name, file);
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    bool ok = fgets(out, (int)cap, fp) != NULL;
    fclose(fp);
    if (ok) out[strcspn(out, "\n")] = '\0';
    return ok;
}

bool spiral_backlight_read(const char *root, char *name, size_t cap,
                           long *current, long *max) {
    DIR *dir = opendir(root);
    if (!dir) return false;
    int best = 0;
    struct dirent *de;
    while ((de = readdir(dir))) {
        if (de->d_name[0] == '.' || strlen(de->d_name) >= cap) continue;
        char type[32] = "", cur[32], top[32];
        if (!read_line(root, de->d_name, "brightness", cur, sizeof(cur)) ||
            !read_line(root, de->d_name, "max_brightness", top, sizeof(top))) continue;
        read_line(root, de->d_name, "type", type, sizeof(type));
        int rank = strcmp(type, "firmware") == 0 ? 3 : strcmp(type, "platform") == 0 ? 2 : 1;
        long m = 0, c = 0;
        if (rank <= best || sscanf(top, "%ld", &m) != 1 || sscanf(cur, "%ld", &c) != 1 || m <= 0)
            continue;
        best = rank;
        snprintf(name, cap, "%s", de->d_name);
        *current = c;
        *max = m;
    }
    closedir(dir);
    return best > 0;
}
