#ifndef SPIRAL_DB_H
#define SPIRAL_DB_H

#include "spiral_learner.h"
#include <stdbool.h>
#include <stddef.h>

/* Resolve effective SQLite3 database path (migrates legacy *.json paths to *.db). */
const char *spiral_db_effective_path(const char *cfg_path, char *out, size_t cap);

/* Load learner stats, transitions, app focus, recent searches, and recent events from SQLite3.
 * If the database is empty and a legacy learner.json exists, imports it once automatically. */
bool spiral_db_load(struct spiral_learner *l, const char *path);

/* Persist all learner state and flush pending events/searches in a single SQLite3 transaction. */
bool spiral_db_save(struct spiral_learner *l, const char *path);

#endif /* SPIRAL_DB_H */
