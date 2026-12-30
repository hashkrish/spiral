#ifndef SPIRAL_WEATHER_H
#define SPIRAL_WEATHER_H

#include "spiral_config.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

/* Keeps the weather cache file current while weather_fetch is on. */
struct spiral_weather {
    pthread_t thread;
    atomic_int state; /* idle, running or done; the worker only sets done */
    atomic_bool cancel;
    char location[SPIRAL_STR_SMALL];    /* requested by the last fetch */
    char cached_for[SPIRAL_STR_SMALL];  /* location of the text we last saved */
    char text[128];                     /* empty when the fetch failed */
    time_t next_fetch;                  /* monotonic */
};

/* True when the location names a place; blank and "Local" do not. */
bool spiral_weather_has_location(const struct spiral_config *cfg);
bool spiral_weather_url(const char *location, char *out, size_t cap);
/* Accepts one line such as "+24°C Partly cloudy", dropping the plus sign. */
bool spiral_weather_parse(const char *reply, char *out, size_t cap);

/* Start or collect a fetch. Returns true when the cache file changed. */
bool spiral_weather_tick(struct spiral_weather *w, const struct spiral_config *cfg);
void spiral_weather_finish(struct spiral_weather *w);

#endif /* SPIRAL_WEATHER_H */
