/* session: the engine, and everything that outlives one request. */

#include "infra/platform.h"
#include "infra/session.h"

#include <stdio.h>
#include <string.h>

loom_engine g_engine;

void loom_lock(void) {
#ifdef _WIN32
    if (g_engine.lock_ready) EnterCriticalSection(&g_engine.lock);
#endif
}

void loom_unlock(void) {
#ifdef _WIN32
    if (g_engine.lock_ready) LeaveCriticalSection(&g_engine.lock);
#endif
}

/* The UI never holds a pointer into the engine: it reads these copies. */
char g_view_text[LOOM_TEXT_CAP];
char g_view_reason[LOOM_REASON_CAP];
loom_tool_event g_view_tools[LOOM_MAX_TOOL_EVENTS];
cui_source g_view_sources[3];
static char g_view_title[3][72];
static char g_view_url[3][192];

/* The model answers in Markdown; the links in it are the sources it used, so
 * the aside shows exactly what this answer cited. */
int loom_collect_links(const char *text, cui_source *out, int cap) {
    int n = 0;
    for (const char *p = text; p && *p && n < cap; p++) {
        if (*p != '[') continue;
        const char *close = strchr(p, ']');
        if (!close || close[1] != '(' || close == p + 1) continue;
        const char *end = strchr(close + 2, ')');
        if (!end || end == close + 2) continue;
        int tl = (int)(close - p - 1), ul = (int)(end - close - 2);
        if (tl >= (int)sizeof g_view_title[0]) tl = (int)sizeof g_view_title[0] - 1;
        if (ul >= (int)sizeof g_view_url[0]) ul = (int)sizeof g_view_url[0] - 1;
        memcpy(g_view_title[n], p + 1, (size_t)tl);
        g_view_title[n][tl] = 0;
        memcpy(g_view_url[n], close + 2, (size_t)ul);
        g_view_url[n][ul] = 0;
        out[n].title = g_view_title[n];
        out[n].url = g_view_url[n];
        out[n].snippet = NULL;
        n++;
        p = end;
    }
    return n;
}

void loom_append(char *buf, int cap, int *len, const char *add) {
    int n = (int)strlen(add);
    int room = cap - *len - 1;
    if (n > room) n = room;
    if (n <= 0) return;
    memcpy(buf + *len, add, (size_t)n);
    *len += n;
    buf[*len] = 0;
}

/* A lead byte says how many bytes its character takes; the continuation bytes
 * that follow it are counted from the end of the buffer. Only the tail can be
 * incomplete, so this stops after four bytes back. */
int loom_utf8_complete_len(const char *s, int len) {
    int back = 0;
    while (back < 3 && back < len) {
        unsigned char c = (unsigned char)s[len - 1 - back];
        if ((c & 0xC0) != 0x80) {
            int need = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
            return back + 1 >= need ? len : len - 1 - back;
        }
        back++;
    }
    return len;   /* no lead byte in the last four: nothing to hold back */
}

/* Call with the lock held. The transcript keeps the last few turns; the request
 * is built from the same list, so what the window shows is what was sent. */
void loom_turn_push(bool mine, const char *text) {
    if (!text || !text[0]) return;
    if (g_engine.turn_count >= LOOM_MAX_TURNS) {
        memmove(&g_engine.turns[0], &g_engine.turns[1], sizeof g_engine.turns[0] * (LOOM_MAX_TURNS - 1));
        g_engine.turn_count = LOOM_MAX_TURNS - 1;
    }
    loom_turn *t = &g_engine.turns[g_engine.turn_count++];
    t->mine = mine;
    size_t n = strlen(text);
    if (n > LOOM_TURN_CAP - 1) n = LOOM_TURN_CAP - 1;
    memcpy(t->text, text, n);
    t->text[n] = 0;
}

void loom_tool_event_add(const char *name, const char *args, const char *result, float seconds, bool running,
                                bool failed) {
    loom_lock();
    if (g_engine.tool_count < LOOM_MAX_TOOL_EVENTS) {
        loom_tool_event *e = &g_engine.tools[g_engine.tool_count++];
        snprintf(e->name, sizeof e->name, "%s", name);
        snprintf(e->args, sizeof e->args, "%s", args);
        snprintf(e->result, sizeof e->result, "%s", result);
        e->seconds = seconds;
        e->running = running;
        e->failed = failed;
    }
    loom_unlock();
}
