/* stream: one request on the wire, and the objects in the answer.
 *
 * The body is built by the worker and handed to `loom_http`, which posts it and
 * reads the server sent events back into the engine. Nothing here knows what a
 * plugin is: it fills the engine's text, reasoning, usage and tool calls, and
 * the provider plugin reads them out. No allocation per token: the stream
 * arrives in pieces and each piece is appended into a fixed buffer. */
#ifndef LOOM_STREAM_H
#define LOOM_STREAM_H

#include "infra/config.h"
#include "infra/json.h"

#include <stdbool.h>

#define LOOM_MAX_CALLS 4

/* One request: what it sends, and the tool calls the model asks for while it
 * answers. One struct, so a second round does not start over. */
typedef struct loom_job {
    loom_llm_config cfg;
    char key[320];
    char messages[24576];          /* the messages array, without the key around it */
    int messages_len;
    char tools[1024];              /* the tools array, empty when there are none */
    bool done;
    bool tool_requested;
    int call_count;
    struct { char id[80]; char name[48]; char args[600]; } calls[LOOM_MAX_CALLS];
} loom_job;

/* The message list is appended to in place, so a tool round can add to it. */
loom_sb loom_job_sb(loom_job *j);
void loom_job_flush(loom_job *j, loom_sb *b);
void loom_job_message(loom_job *j, const char *role, const char *text);

/* Posts the body and reads the stream until it ends or the caller cancels. */
bool loom_http(loom_job *job, const char *body, int body_len);

/* Records why the request failed, in words the window can show. */
void loom_set_error(const char *msg);

#endif /* LOOM_STREAM_H */
