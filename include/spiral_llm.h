#ifndef SPIRAL_LLM_H
#define SPIRAL_LLM_H

#include "spiral_actions.h"
#include "spiral_config.h"
#include "spiral_learner.h"
#include "spiral_widgets.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

struct spiral_llm_request {
    uint64_t prompt_id;
    char system_prompt[2048];
    char user_prompt[8192];
    char widget_ids[SPIRAL_MAX_WIDGETS][SPIRAL_STR_SMALL];
    size_t widget_count;
};

struct spiral_llm_response {
    uint64_t prompt_id;
    bool ok;
    bool online;
    char error[SPIRAL_STR_MED];
    char status[SPIRAL_STR_MED];
    char insight[SPIRAL_STR_LONG];
    char ids[SPIRAL_MAX_WIDGETS][SPIRAL_STR_SMALL];
    double scores[SPIRAL_MAX_WIDGETS];
    char hints[SPIRAL_MAX_WIDGETS][SPIRAL_STR_MED];
    size_t count;
    /* Unvalidated; only ever set for a user prompt's response. */
    struct spiral_action_proposal actions[SPIRAL_MAX_ACTIONS];
    size_t action_count;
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
    unsigned config_generation;
    uint64_t next_prompt_id;
    pid_t child_pid;
    int child_status;
    struct spiral_llm_request pending;
    struct spiral_llm_response result;
};

#define SPIRAL_LLM_RESPONSE_LIMIT (1024u * 1024u)
bool spiral_llm_endpoint_allowed(const char *endpoint);
void spiral_llm_init(struct spiral_llm_client *client, const struct spiral_llm_config *cfg);
void spiral_llm_update_config(struct spiral_llm_client *client, const struct spiral_llm_config *cfg);
void spiral_llm_destroy(struct spiral_llm_client *client);

/* Reap a child alongside the worker, recording the Codex exit status if applicable. */
pid_t spiral_llm_reap_child(struct spiral_llm_client *client, int *status);

/* Queue a request and return its prompt ID, or 0 for background or skipped requests. */
uint64_t spiral_llm_request_sync(struct spiral_llm_client *client,
                             const struct spiral_config *cfg,
                             const struct spiral_learner *learner,
                             const struct spiral_widget_store *widgets,
                             const char *user_message);

/* Non-blocking poll for completed LLM response. Returns true if a new result was copied. */
bool spiral_llm_poll_result(struct spiral_llm_client *client,
                            struct spiral_llm_response *out);

bool spiral_llm_is_busy(struct spiral_llm_client *client);

#endif /* SPIRAL_LLM_H */
