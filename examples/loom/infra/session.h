/* session: the engine, and everything that outlives one request.
 *
 * The engine lives outside plugin state on purpose: turning a plugin off
 * rebuilds every state, and that must not throw away an answer already on
 * the wire. The UI never holds a pointer into it; it reads the copies below,
 * which are refreshed under the same lock.
 *
 * The transport in `stream.c` and `worker.c` fills this; the provider plugin
 * reads it and hands the window a reply view. */
#ifndef LOOM_SESSION_H
#define LOOM_SESSION_H

#include "core/chat.h"
#include "infra/platform.h"

#include <cui/cui.h>
#include <stdbool.h>

#define LOOM_TEXT_CAP    16384
#define LOOM_REASON_CAP   8192

typedef enum loom_net_state {
    LOOM_NET_IDLE = 0,             /* nothing asked yet */
    LOOM_NET_REQUEST,              /* connecting, waiting for the first token */
    LOOM_NET_STREAM,               /* tokens are arriving */
    LOOM_NET_TOOL,                 /* a tool is running, the next turn follows */
    LOOM_NET_DONE,
    LOOM_NET_FAILED,
    LOOM_NET_STOPPED
} loom_net_state;

typedef struct loom_engine {
    loom_net_state state;
    bool busy;
    volatile bool cancel;
    char text[LOOM_TEXT_CAP];
    int text_len;
    char reasoning[LOOM_REASON_CAP];
    int reasoning_len;
    char error[320];
    double started, ended;
    int prompt_tokens, completion_tokens;
    loom_tool_event tools[LOOM_MAX_TOOL_EVENTS];
    int tool_count;
    loom_turn turns[LOOM_MAX_TURNS];
    int turn_count;
#ifdef _WIN32
    CRITICAL_SECTION lock;
    bool lock_ready;
#endif
} loom_engine;

extern loom_engine g_engine;

/* The UI never holds a pointer into the engine: it reads these copies. */
extern char g_view_text[LOOM_TEXT_CAP];
extern char g_view_reason[LOOM_REASON_CAP];
extern loom_tool_event g_view_tools[LOOM_MAX_TOOL_EVENTS];
extern cui_source g_view_sources[3];

void loom_lock(void);
void loom_unlock(void);

/* Appends, never past the buffer: the stream arrives in pieces. */
void loom_append(char *buf, int cap, int *len, const char *add);

/* The length of the longest prefix that ends on a character boundary. A stream
 * arrives in pieces that can cut a multi byte character in half, and half a
 * character is not text: the renderer gets the prefix, the rest next frame. */
int loom_utf8_complete_len(const char *s, int len);

/* Call with the lock held. The transcript keeps the last few turns; the request
 * is built from the same list, so what the window shows is what was sent. */
void loom_turn_push(bool mine, const char *text);
void loom_tool_event_add(const char *name, const char *args, const char *result, float seconds, bool running,
                         bool failed);

/* The model answers in Markdown; the links in it are the sources it used, so
 * the aside shows exactly what this answer cited. */
int loom_collect_links(const char *text, cui_source *out, int cap);

#endif /* LOOM_SESSION_H */
