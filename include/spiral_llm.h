#ifndef SPIRAL_LLM_H
#define SPIRAL_LLM_H

#include "spiral_config.h"
#include "spiral_learner.h"
#include "spiral_widgets.h"
#include <pthread.h>
#include <stdbool.h>

struct spiral_llm_request {
    char system_prompt[1024];
    char user_prompt[4096];
    char widget_ids[SPIRAL_MAX_WIDGETS][SPIRAL_STR_SMALL];
    size_t widget_count;
};

struct spiral_llm_response {
    bool ok;
    bool online;
    char error[SPIRAL_STR_MED];
    char status[SPIRAL_STR_MED];
    char insight[SPIRAL_STR_LONG];
    char ids[SPIRAL_MAX_WIDGETS][SPIRAL_STR_SMALL];
    double scores[SPIRAL_MAX_WIDGETS];
    char hints[SPIRAL_MAX_WIDGETS][SPIRAL_STR_MED];
    size_t count;
};

struct spiral_llm_client {
    struct spiral_llm_config cfg;
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool running;
    bool stop;
    bool has_pending;
    bool has_result;
    bool in_flight;
    struct spiral_llm_request pending;
    struct spiral_llm_response result;
};

#define SPIRAL_LLM_RESPONSE_LIMIT (1024u * 1024u)
bool spiral_llm_endpoint_allowed(const char *endpoint);
void spiral_llm_init(struct spiral_llm_client *client, const struct spiral_llm_config *cfg);
void spiral_llm_update_config(struct spiral_llm_client *client, const struct spiral_llm_config *cfg);
void spiral_llm_destroy(struct spiral_llm_client *client);

/* Queue an async sync request to the configured local LLM (non-blocking). */
void spiral_llm_request_sync(struct spiral_llm_client *client,
                             const struct spiral_config *cfg,
                             const struct spiral_learner *learner,
                             const struct spiral_widget_store *widgets,
                             const char *user_message);

/* Non-blocking poll for completed LLM response. Returns true if a new result was copied. */
bool spiral_llm_poll_result(struct spiral_llm_client *client,
                            struct spiral_llm_response *out);

bool spiral_llm_is_busy(struct spiral_llm_client *client);

#endif /* SPIRAL_LLM_H */
