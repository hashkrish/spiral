#ifndef SPIRAL_OSD_H
#define SPIRAL_OSD_H

/* Media, volume and brightness keys: pure mapping and step maths. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Shared by the media keys and the Media app. -l 1.0 caps the volume at 100%. */
#define SPIRAL_CMD_VOL_UP    "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+"
#define SPIRAL_CMD_VOL_DOWN  "wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%-"
#define SPIRAL_CMD_MUTE      "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle"
#define SPIRAL_CMD_MIC_MUTE  "wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle"
#define SPIRAL_CMD_GET_SINK  "wpctl get-volume @DEFAULT_AUDIO_SINK@"
#define SPIRAL_CMD_GET_MIC   "wpctl get-volume @DEFAULT_AUDIO_SOURCE@"
#define SPIRAL_CMD_PLAY      "playerctl play-pause"
#define SPIRAL_CMD_PAUSE     "playerctl pause"
#define SPIRAL_CMD_NEXT      "playerctl next"
#define SPIRAL_CMD_PREV      "playerctl previous"
#define SPIRAL_CMD_STOP      "playerctl stop"

enum spiral_media_key {
    MKEY_NONE = 0,
    MKEY_VOL_UP,
    MKEY_VOL_DOWN,
    MKEY_MUTE,
    MKEY_MIC_MUTE,
    MKEY_PLAY,
    MKEY_PAUSE,
    MKEY_NEXT,
    MKEY_PREV,
    MKEY_STOP,
    MKEY_BRIGHT_UP,
    MKEY_BRIGHT_DOWN
};

enum spiral_media_key spiral_media_key_for_sym(uint32_t keysym);
/* Usable on the lock screen: speaker volume, play/pause and brightness. */
bool spiral_media_key_allowed_locked(enum spiral_media_key key);
/* Held keys repeat only for stepped values. */
bool spiral_media_key_repeats(enum spiral_media_key key);

/* Parses "Volume: 0.45 [MUTED]" from wpctl get-volume. */
bool spiral_parse_volume(const char *text, int *percent, bool *muted);

/* One 5% step (at least 1), never below 1% of max and never 0. */
long spiral_brightness_step(long current, long max, int dir);

/* Picks a device under root (normally /sys/class/backlight): firmware,
 * then platform, then raw. */
bool spiral_backlight_read(const char *root, char *name, size_t cap,
                           long *current, long *max);

#endif /* SPIRAL_OSD_H */
