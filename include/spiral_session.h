#ifndef SPIRAL_SESSION_H
#define SPIRAL_SESSION_H

#include <stdbool.h>

/* Hands the session environment to systemd user and D-Bus activated services,
 * such as desktop portals. Does nothing for a nested or headless compositor. */
void spiral_session_export_env(bool real_session);

#endif
