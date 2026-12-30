#include "spiral_session.h"

#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

void spiral_session_export_env(bool real_session) {
    if (!real_session) return;

    static char *const names[] = {
        "WAYLAND_DISPLAY", "DISPLAY", "XDG_CURRENT_DESKTOP",
        "XDG_SESSION_TYPE", "XDG_SESSION_DESKTOP",
    };
    char *argv[3 + sizeof(names) / sizeof(names[0])] = {
        "dbus-update-activation-environment", "--systemd",
    };
    size_t n = 2;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (getenv(names[i])) argv[n++] = names[i];
    }

    /* Not waited for: the compositor's child reaper collects it. */
    pid_t pid;
    int err = posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ);
    if (err) {
        fprintf(stderr, "spiral: cannot export the session environment: %s\n", strerror(err));
    }
}
