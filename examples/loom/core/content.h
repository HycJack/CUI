/* content: the scripted conversation, the models, the sources.
 *
 * The demo's words, kept apart from the plugins that draw them: a plugin that
 * shows sources and a provider that cites them should agree on what a source
 * is without either owning the list. */
#ifndef LOOM_CONTENT_H
#define LOOM_CONTENT_H

#include <cui/cui.h>

/* What the model picker offers, and what the header chips call the model. */
extern const cui_model loom_models[];
#define LOOM_MODEL_COUNT 3

/* The citations the scripted answer used. */
extern const cui_source loom_sources[];
#define LOOM_SOURCE_COUNT 3

/* The scripted answer, the one the demo shows with no key configured. */
extern const char loom_answer_text[];

/* The question the transcript opens with. The window draws it and the request
 * carries it, so the two cannot drift apart. */
extern const char loom_opening_question[];

/* The sessions the sidebar lists: the newest first, and how long ago each was
 * touched, which is the one thing the row says at its right edge. */
typedef struct loom_chat_row {
    const char *title;
    const char *ago;
} loom_chat_row;

extern const loom_chat_row loom_chats_today[];
extern const loom_chat_row loom_chats_week[];
#define LOOM_CHATS_TODAY 3
#define LOOM_CHATS_WEEK 4

#endif /* LOOM_CONTENT_H */
