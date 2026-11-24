/* The chat service: the data a plugin reads and writes.
 *
 * One struct, no interface: a plugin reads and writes this state directly, the
 * way a plugin reads its context's services. It is kept apart from the kernel
 * so a rebuild of the plugin tree cannot lose the conversation. */
#ifndef LOOM_CHAT_H
#define LOOM_CHAT_H

#include <cui/cui.h>

/* ------------------------------------------------------------------------ */
/* The chat service: the data a plugin reads and writes                     */
/* ------------------------------------------------------------------------ */

/* One tool the model called, as the conversation draws it. The transport fills
 * it; the card never learns whether a person or a model asked. */

#define LOOM_MAX_TOOL_EVENTS 4
#define LOOM_MAX_TABS 6
typedef struct loom_tool_event {
    char name[32];
    char args[192];
    char result[256];
    float seconds;
    bool running;
    bool failed;                   /* the tool answered with an error */
} loom_tool_event;

/* One line of the transcript. Kept in the engine, next to the request, so a
 * plugin rebuild cannot lose the conversation. */
#define LOOM_MAX_TURNS 10
#define LOOM_TURN_CAP 900
typedef struct loom_turn {
    bool mine;                     /* true: the person asked, false: the model */
    char text[LOOM_TURN_CAP];
} loom_turn;

typedef struct loom_app {
    int chat;                      /* which conversation the sidebar has selected */
    char draft[2048];              /* what the composer holds */
    char asked[2048];              /* the question that was sent last */
    int model;
    int vote;
    double started;                /* when the current answer began, < 0 idle */
    double settle;                 /* keep the newest line in view until then */
    bool asked_once;
    bool reask;                    /* the same question again, so it is not repeated */
    const char *files[4];
    int file_count;
    int removed;
    char filter[64];               /* the sidebar's chat search */
    bool narrow;                   /* a phone-sized window */
    bool drawer;                   /* the chat list as a sheet on a narrow window */
    bool plugins_open;             /* the plugin manager dialog */
    bool settings_open;            /* the model settings dialog */
    /* The left sidebar: a column, or a 56pt rail of its own controls. */
    bool rail;
    /* The right sidebar: which panes are showing, which one is in front, and
     * how much of the width the column takes. */
    char aside_hidden[LOOM_MAX_TABS][16];
    int aside_hidden_count;
    const char *aside_active;
    bool aside_open;
    bool aside_guide;              /* the default page: what this column can show */
    bool aside_seeded;             /* the panel opens on its own only where it can dock */
    float aside_ratio;
    bool aside_full;               /* the fullscreen presentation */
} loom_app;

/* What a responder plugin returns for the current question. The renderer
 * draws it and never needs to know where the words came from. */
typedef struct loom_reply {
    const char *answer;
    const cui_source *sources;
    int source_count;
    float think_at;                /* reasoning starts to settle, seconds */
    float tool_at;                 /* the tool call appears */
    float tool_done_at;            /* ... and finishes */
    float answer_at;               /* the answer starts to type */
    float cite_at;                 /* citations and actions appear */
    float total;                   /* the answer is over */
    /* A provider that streams fills these instead of the timings above: the
     * text arrives already typed, so nothing animates it a second time. */
    bool live_text;
    bool streaming;
    bool stopped;                  /* the user stopped it before it finished */
    bool failed;
    const char *error;
    char error_buf[320];           /* where a provider puts the text `error` points at */
    const char *reasoning;
    const loom_tool_event *tools;
    int tool_count;
    int prompt_tokens;
    int completion_tokens;
    /* The turns before this one, so the transcript and the request agree. */
    loom_turn turns[LOOM_MAX_TURNS];
    int turn_count;
} loom_reply;

#endif /* LOOM_CHAT_H */
