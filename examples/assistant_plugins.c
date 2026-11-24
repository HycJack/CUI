/* Muse, assembled from plugins.
 *
 * The assistant example with no interface written into the app: a kernel of
 * about 300 lines owns the frame, and every piece you can see - the sidebar,
 * the chat list, the reasoning block, the tool call card, the sources, the
 * plan, the composer, the model chip, the plugin manager - is a plugin that
 * registered itself. The design follows DeepSeek Harness (a Cordis host):
 *
 *   muse_plugin     the module shape: id, inject, provides, a system prompt
 *                   section, per plugin state, apply and dispose
 *   muse_ctx        what apply receives: the services it can register into
 *   muse_patches    cordis.patch.yml in C: one line per plugin to disable
 *   muse_slots      named regions the shell draws; plugins add into them
 *   muse_hooks      the request waterfall: pre_send, send, generate, after
 *
 * Turn a plugin off in the Plugins dialog (the switch at its right) and the
 * part of the window it owned disappears, including the one that answers:
 *
 *   sidebar      the left column
 *   conversation the messages, and what a reply looks like while it arrives
 *   sources      the citations on the right
 *   llm          the real model, over HTTP, streaming into the same slots
 *   mock-llm     the scripted answer, when no key is configured
 *
 * That is the point of the exercise: the window is a composition, not a
 * function. A plugin that is off is simply not in the composition.
 *
 * The model seam is a provider plugin, as in DeepSeek Harness: `llm` reads its
 * config (base URL, model, key, temperature, system prompt) from
 * %APPDATA%\Muse\llm.json, streams a chat completion, runs the tools the model
 * asks for and appends the result to the same text the scripted responder
 * writes. With no key it declines, and `mock-llm` answers instead, so the demo
 * still runs offline. */
#include <cui/cui.h>
#include <cui/cui_app.h>

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <sys/stat.h>
#endif

/* ------------------------------------------------------------------------ */
/* The chat service: the data a plugin reads and writes                     */
/* ------------------------------------------------------------------------ */

/* One tool the model called, as the conversation draws it. The transport fills
 * it; the card never learns whether a person or a model asked. */
#define MUSE_MAX_TOOL_EVENTS 4
#define MUSE_MAX_TABS 6
typedef struct muse_tool_event {
    char name[32];
    char args[192];
    char result[256];
    float seconds;
    bool running;
    bool failed;                   /* the tool answered with an error */
} muse_tool_event;

/* One line of the transcript. Kept in the engine, next to the request, so a
 * plugin rebuild cannot lose the conversation. */
#define MUSE_MAX_TURNS 10
#define MUSE_TURN_CAP 900
typedef struct muse_turn {
    bool mine;                     /* true: the person asked, false: the model */
    char text[MUSE_TURN_CAP];
} muse_turn;

typedef struct muse_app {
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
    char aside_hidden[MUSE_MAX_TABS][16];
    int aside_hidden_count;
    const char *aside_active;
    bool aside_open;
    bool aside_guide;              /* the default page: what this column can show */
    bool aside_seeded;             /* the panel opens on its own only where it can dock */
    float aside_ratio;
    bool aside_full;               /* the fullscreen presentation */
} muse_app;

/* What a responder plugin returns for the current question. The renderer
 * draws it and never needs to know where the words came from. */
typedef struct muse_reply {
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
    const muse_tool_event *tools;
    int tool_count;
    int prompt_tokens;
    int completion_tokens;
    /* The turns before this one, so the transcript and the request agree. */
    muse_turn turns[MUSE_MAX_TURNS];
    int turn_count;
} muse_reply;

/* ------------------------------------------------------------------------ */
/* The kernel: services, slots, hooks, lifecycle                            */
/* ------------------------------------------------------------------------ */

#define MUSE_MAX_PLUGINS 16
#define MUSE_MAX_DRAWS   32
#define MUSE_MAX_HOOKS    8
#define MUSE_MAX_TOOLS    8
#define MUSE_MAX_PROMPTS  8
#define MUSE_STATE_CAP  2048

/* The regions the shell draws. A plugin names the one it adds into. */
typedef enum muse_slot {
    MUSE_SLOT_ROOT = 0,
    MUSE_SLOT_TOPBAR,
    MUSE_SLOT_SIDEBAR,
    MUSE_SLOT_CHAT_HEAD,
    MUSE_SLOT_CHAT_TOOLS,          /* the end of the conversation header's row */
    MUSE_SLOT_CHAT_BODY,
    MUSE_SLOT_CHAT_FOOT,
    MUSE_SLOT_ASIDE,
    MUSE_SLOT_OVERLAY,
    MUSE_SLOT_COUNT
} muse_slot;

/* The request waterfall. Each hook decides what happens next, in order. */
typedef enum muse_hook {
    MUSE_HOOK_PRE_SEND = 0,        /* may rewrite or refuse the draft */
    MUSE_HOOK_SEND,                /* the question was appended */
    MUSE_HOOK_GENERATE,            /* fill the reply: the model seam */
    MUSE_HOOK_AFTER,               /* the answer is on screen */
    MUSE_HOOK_COUNT
} muse_hook;

typedef struct muse_kernel muse_kernel;
typedef struct muse_ctx muse_ctx;

typedef void (*muse_draw_fn)(cui_ctx *ui, muse_ctx *ctx);
typedef void (*muse_hook_fn)(cui_ctx *ui, muse_ctx *ctx, void *event);

/* The module shape: what a plugin file exports. */
typedef struct muse_plugin {
    const char *id;                /* the name patches and the dialog use */
    const char *inject;            /* services it needs, space separated */
    const char *provides;          /* services it adds, space separated */
    const char *description;       /* one line, shown in the plugin manager */
    const char *prompt;            /* a system prompt section, if it has one */
    int state_size;                /* bytes of state the kernel keeps for it */
    bool pinned;                   /* in the base bundle: the manager cannot turn it off */
    void (*apply)(muse_ctx *ctx);  /* register into slots, hooks and tools */
    void (*dispose)(muse_ctx *ctx);
} muse_plugin;

/* What apply receives. One per plugin, made fresh when the tree is applied. */
struct muse_ctx {
    muse_kernel *k;
    const muse_plugin *plugin;
    void *state;
};

typedef struct muse_draw {
    muse_slot slot;
    int order;                     /* lower draws first within a slot */
    muse_draw_fn fn;
    const muse_plugin *owner;
} muse_draw;

typedef struct muse_hook_entry {
    muse_hook hook;
    muse_hook_fn fn;
    const muse_plugin *owner;
} muse_hook_entry;

typedef struct muse_tool {
    const char *name;
    const char *description;
    const char *params;            /* the JSON schema the model is given, "" for none */
    const muse_plugin *owner;
} muse_tool;

typedef struct muse_prompt {
    const char *text;
    const muse_plugin *owner;
} muse_prompt;

/* A pane type of the right sidebar, as Cordis registers a tab type: the
 * declaration names it, another plugin draws its body into the dock. */
typedef struct muse_right_tab {
    const char *id;                /* stable identity: a title can be retitled */
    const char *title;             /* the chip, and the guide card's name */
    const char *icon;
    const char *detail;            /* the line under the guide card's title */
    int order;                     /* lower sorts first in the strip */
    muse_draw_fn draw;
    const muse_plugin *owner;
} muse_right_tab;

typedef struct muse_instance {
    const muse_plugin *plugin;
    bool enabled;
    bool pending;                  /* an injected service is missing */
    bool from_patch;               /* its default came from the patch table */
    void *state;
} muse_instance;

struct muse_kernel {
    muse_app *app;
    muse_instance instances[MUSE_MAX_PLUGINS];
    int instance_count;
    muse_draw draws[MUSE_MAX_DRAWS];
    int draw_count;
    muse_hook_entry hooks[MUSE_MAX_HOOKS];
    int hook_count;
    muse_tool tools[MUSE_MAX_TOOLS];
    int tool_count;
    muse_prompt prompts[MUSE_MAX_PROMPTS];
    int prompt_count;
    muse_right_tab tabs[MUSE_MAX_TABS];
    int tab_count;
    bool dirty;                    /* rebuild the composition next frame */
    unsigned char state_pool[MUSE_MAX_PLUGINS][MUSE_STATE_CAP];
};

/* What a plugin may do from apply. The prompt section is declared in the
 * descriptor, not registered, as Cordis does with systemPrompt.section. */
static void muse_add_draw(muse_ctx *c, muse_slot slot, int order, muse_draw_fn fn);
static void muse_add_hook(muse_ctx *c, muse_hook hook, muse_hook_fn fn);
static void muse_add_tool(muse_ctx *c, const char *name, const char *description, const char *params);
static void muse_add_tab(muse_ctx *c, const char *id, const char *title, const char *icon, const char *detail,
                         int order, muse_draw_fn draw);

/* What a plugin may do from a slot or a hook. */
static void muse_draw_slot(cui_ctx *ui, muse_kernel *k, muse_slot slot);   /* draw a region's plugins */
static bool muse_slot_any(const muse_kernel *k, muse_slot slot);          /* does any plugin draw there */
static bool muse_send(cui_ctx *ui, muse_kernel *k);                    /* the composer's send */
static bool muse_generate(cui_ctx *ui, muse_kernel *k, muse_reply *out);

/* The event a pre_send or send hook receives. */
typedef struct muse_send_event {
    char *draft;
    int cap;
    bool accepted;
} muse_send_event;

/* ------------------------------------------------------------------------ */
/* Shared content: the scripted conversation, the models, the sources       */
/* ------------------------------------------------------------------------ */

static const cui_model muse_models[] = {
    { "Atlas", "Longer answers, reads files and code", "New", CUI_ICON_LAYERS },
    { "Atlas Fast", "Short answers in about a second", NULL, CUI_ICON_ZAP },
    { "Atlas Mini", "Runs on your own machine", NULL, CUI_ICON_BOX },
};

static const cui_source muse_sources[] = {
    { "Immediate mode GUIs and why they keep coming back", "https://fieldnotes.dev/immediate-mode", "Retained and immediate mode toolkits and the trade offs between them." },
    { "Notes on subpixel text positioning", "https://glyphlab.io/notes/subpixel", "Shaping, hinting and subpixel positioning explained with examples." },
    { "Spring physics for interface motion", "https://motionbook.dev/springs", "Why spring physics feel more natural than cubic beziers for interface motion." },
};

static const char muse_answer_text[] =
    "Mostly because they do very little per frame. The interface is rebuilt from your data each frame, laid out "
    "in one pass and drawn in a handful of batches, so there is no tree of widget objects to keep in sync.\n\n"
    "Text is the expensive part, which is why glyphs are rasterized once into an atlas and reused. And motion "
    "feels quick when it is driven by springs that respond to input at once, instead of fixed length curves.";

/* The sessions the sidebar lists: the newest first, and how long ago each was
 * touched, which is the one thing the row says at its right edge. */
typedef struct muse_chat_row {
    const char *title;
    const char *ago;
} muse_chat_row;

static const muse_chat_row muse_chats_today[] = {
    { "Why immediate mode feels fast", "2m" },
    { "Quarterly report summary", "1h" },
    { "Spring presets for menus", "3h" },
};
static const muse_chat_row muse_chats_week[] = {
    { "Gantt chart layout ideas", "Tue" },
    { "Kanban drag and drop", "Mon" },
    { "Color palette for charts", "Sun" },
    { "Release notes draft", "Fri" },
};
enum { MUSE_CHATS_TODAY = (int)(sizeof muse_chats_today / sizeof *muse_chats_today) };
enum { MUSE_CHATS_WEEK = (int)(sizeof muse_chats_week / sizeof *muse_chats_week) };

/* ------------------------------------------------------------------------ */
/* json: enough to read a streamed completion, and to write a config file   */
/* ------------------------------------------------------------------------ */

/* A full parser would be more code than the example. This walks objects by
 * name and decodes strings properly, including \u escapes and surrogate
 * pairs, which is what a Chinese answer needs. */

static const char *muse_j_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static const char *muse_j_past_string(const char *p) {
    p++;
    while (*p) {
        if (*p == '\\' && p[1]) p += 2;
        else if (*p == '"') return p + 1;
        else p++;
    }
    return p;
}

static void muse_utf8_put(char *out, int cap, int *len, unsigned cp) {
    int n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (*len + n >= cap) return;
    if (n == 1) out[(*len)++] = (char)cp;
    else if (n == 2) {
        out[(*len)++] = (char)(0xC0 | (cp >> 6));
        out[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else if (n == 3) {
        out[(*len)++] = (char)(0xE0 | (cp >> 12));
        out[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        out[(*len)++] = (char)(0xF0 | (cp >> 18));
        out[(*len)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*len)++] = (char)(0x80 | (cp & 0x3F));
    }
}

static unsigned muse_hex4(const char *p) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char h = p[i];
        if (!h) return v;
        v = v * 16 + (unsigned)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
    }
    return v;
}

/* Reads the string at p (which points at the opening quote) into out. */
static const char *muse_j_string(const char *p, char *out, int cap) {
    int n = 0;
    if (out && cap) out[0] = 0;
    if (!p || *p != '"') return p;
    p++;
    while (*p && *p != '"') {
        unsigned c = (unsigned char)*p;
        if (c == '\\' && p[1]) {
            p++;
            char e = *p;
            if (e == 'n') { c = '\n'; p++; }
            else if (e == 't') { c = '\t'; p++; }
            else if (e == 'r') { c = '\r'; p++; }
            else if (e == 'b') { c = '\b'; p++; }
            else if (e == 'f') { c = '\f'; p++; }
            else if (e == 'u') {
                unsigned cp = muse_hex4(p + 1);
                p += 5;
                if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = muse_hex4(p + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                muse_utf8_put(out, cap, &n, cp);
                continue;
            } else { c = (unsigned char)e; p++; }
        } else p++;
        if (n + 1 < cap) out[n++] = (char)c;
    }
    if (out && cap) out[n] = 0;
    return *p == '"' ? p + 1 : p;
}

static const char *muse_j_skip(const char *p) {
    p = muse_j_ws(p);
    if (*p == '"') return muse_j_past_string(p);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') { p = muse_j_past_string(p); continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                if (--depth == 0) return p + 1;
            }
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

/* The value of a key in the object at obj, or NULL. */
static const char *muse_j_field(const char *obj, const char *key) {
    if (!obj) return NULL;
    const char *p = muse_j_ws(obj);
    if (*p != '{') return NULL;
    p++;
    for (;;) {
        char name[48];
        p = muse_j_ws(p);
        if (*p != '"') return NULL;
        p = muse_j_string(p, name, sizeof name);
        p = muse_j_ws(p);
        if (*p != ':') return NULL;
        p = muse_j_ws(p + 1);
        if (strcmp(name, key) == 0) return p;
        p = muse_j_ws(muse_j_skip(p));
        if (*p != ',') return NULL;
        p++;
    }
}

static const char *muse_j_first(const char *arr) {
    if (!arr) return NULL;
    arr = muse_j_ws(arr);
    if (*arr != '[') return NULL;
    arr = muse_j_ws(arr + 1);
    return *arr == ']' ? NULL : arr;
}

/* A small string builder: a buffer, a length and a capacity. */
typedef struct muse_sb { char *p; int len, cap; } muse_sb;

static void muse_sb_raw(muse_sb *b, const char *s, int n) {
    if (n < 0) n = (int)strlen(s);
    if (b->p && b->len + n < b->cap) memcpy(b->p + b->len, s, (size_t)n);
    b->len += n;
    if (b->p && b->cap > 0) b->p[b->len < b->cap ? b->len : b->cap - 1] = 0;
}

static void muse_sb_puts(muse_sb *b, const char *s) { muse_sb_raw(b, s, -1); }

static void muse_sb_printf(muse_sb *b, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) muse_sb_raw(b, tmp, n >= (int)sizeof tmp ? (int)sizeof tmp - 1 : n);
}

/* A JSON string literal: quotes and escapes included. */
static void muse_sb_json(muse_sb *b, const char *s) {
    muse_sb_raw(b, "\"", 1);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { char e[2] = { '\\', (char)c }; muse_sb_raw(b, e, 2); }
        else if (c == '\n') muse_sb_raw(b, "\\n", 2);
        else if (c == '\r') muse_sb_raw(b, "\\r", 2);
        else if (c == '\t') muse_sb_raw(b, "\\t", 2);
        else if (c < 0x20) muse_sb_printf(b, "\\u%04x", c);
        else muse_sb_raw(b, (const char *)&c, 1);
    }
    muse_sb_raw(b, "\"", 1);
}

/* ------------------------------------------------------------------------ */
/* llm-config: where the model is, and the key that reaches it              */
/* ------------------------------------------------------------------------ */

/* The shape DeepSeek Harness calls a config schema: every field has a default
 * compiled in, the file overrides what it sets, and the environment covers the
 * key so it need not sit on disk at all. */
typedef struct muse_llm_config {
    char base_url[192];
    char model[96];
    char api_key[256];
    char api_key_env[48];
    char extra_system[512];
    float temperature;
    int max_tokens;
    int context_window;
    bool stream;
} muse_llm_config;

static muse_llm_config g_llm = {
    .base_url = "https://maas.hikvision.com.cn/v1",
    .model = "DeepSeek-V4-Flash-0731",
    .api_key_env = "MAAS_API_KEY",
    .extra_system = "Answer in two short paragraphs and cite the links you used.",
    .temperature = 0.7f,
    .max_tokens = 1024,
    .context_window = 128000,
    .stream = true,
};

static void muse_muse_dir(char *out, int cap) {
#ifdef _WIN32
    const char *base = getenv("APPDATA");
    snprintf(out, (size_t)cap, "%s\\Muse", base && base[0] ? base : ".");
#else
    const char *home = getenv("HOME");
    snprintf(out, (size_t)cap, "%s/.config/muse", home && home[0] ? home : ".");
#endif
}

static void muse_llm_config_path(char *out, int cap) {
    char dir[512];
    muse_muse_dir(dir, sizeof dir);
#ifdef _WIN32
    snprintf(out, (size_t)cap, "%s\\llm.json", dir);
#else
    snprintf(out, (size_t)cap, "%s/llm.json", dir);
#endif
}

static void muse_make_dir(const char *dir) {
#ifdef _WIN32
    CreateDirectoryA(dir, NULL);
#else
    mkdir(dir, 0755);
#endif
}

static void muse_llm_config_load(void) {
    char path[512];
    muse_llm_config_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    static char buf[8192];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    const char *v;
    if ((v = muse_j_field(buf, "base_url"))) muse_j_string(v, g_llm.base_url, sizeof g_llm.base_url);
    if ((v = muse_j_field(buf, "model"))) muse_j_string(v, g_llm.model, sizeof g_llm.model);
    if ((v = muse_j_field(buf, "api_key"))) muse_j_string(v, g_llm.api_key, sizeof g_llm.api_key);
    if ((v = muse_j_field(buf, "api_key_env"))) muse_j_string(v, g_llm.api_key_env, sizeof g_llm.api_key_env);
    if ((v = muse_j_field(buf, "extra_system"))) muse_j_string(v, g_llm.extra_system, sizeof g_llm.extra_system);
    if ((v = muse_j_field(buf, "temperature"))) g_llm.temperature = (float)atof(v);
    if ((v = muse_j_field(buf, "max_tokens"))) g_llm.max_tokens = atoi(v);
    if ((v = muse_j_field(buf, "context_window"))) g_llm.context_window = atoi(v);
    if ((v = muse_j_field(buf, "stream"))) g_llm.stream = strncmp(v, "true", 4) == 0;
}

static void muse_llm_config_save(void) {
    char dir[512], path[512], text[4096];
    muse_muse_dir(dir, sizeof dir);
    muse_make_dir(dir);
    muse_llm_config_path(path, sizeof path);
    muse_sb b = { text, 0, (int)sizeof text };
    muse_sb_puts(&b, "{\n  \"base_url\": ");
    muse_sb_json(&b, g_llm.base_url);
    muse_sb_puts(&b, ",\n  \"model\": ");
    muse_sb_json(&b, g_llm.model);
    muse_sb_puts(&b, ",\n  \"api_key\": ");
    muse_sb_json(&b, g_llm.api_key);
    muse_sb_puts(&b, ",\n  \"api_key_env\": ");
    muse_sb_json(&b, g_llm.api_key_env);
    muse_sb_puts(&b, ",\n  \"extra_system\": ");
    muse_sb_json(&b, g_llm.extra_system);
    muse_sb_printf(&b, ",\n  \"temperature\": %.2f", (double)g_llm.temperature);
    muse_sb_printf(&b, ",\n  \"max_tokens\": %d", g_llm.max_tokens);
    muse_sb_printf(&b, ",\n  \"context_window\": %d", g_llm.context_window);
    muse_sb_printf(&b, ",\n  \"stream\": %s\n}\n", g_llm.stream ? "true" : "false");
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(text, 1, (size_t)(b.len < b.cap ? b.len : b.cap - 1), f);
    fclose(f);
}

/* The key in force: what the file holds, else the environment variable. */
static const char *muse_llm_key(void) {
    if (g_llm.api_key[0]) return g_llm.api_key;
    if (g_llm.api_key_env[0]) {
        const char *v = getenv(g_llm.api_key_env);
        if (v && v[0]) return v;
    }
    return "";
}

/* ------------------------------------------------------------------------ */
/* llm: the transport behind the generate hook                              */
/* ------------------------------------------------------------------------ */

#define MUSE_TEXT_CAP    16384
#define MUSE_REASON_CAP   8192
#define MUSE_MAX_CALLS       4

typedef enum muse_net_state {
    MUSE_NET_IDLE = 0,             /* nothing asked yet */
    MUSE_NET_REQUEST,              /* connecting, waiting for the first token */
    MUSE_NET_STREAM,               /* tokens are arriving */
    MUSE_NET_TOOL,                 /* a tool is running, the next turn follows */
    MUSE_NET_DONE,
    MUSE_NET_FAILED,
    MUSE_NET_STOPPED
} muse_net_state;

/* The engine lives outside plugin state on purpose: turning a plugin off
 * rebuilds every state, and that must not throw away an answer already on
 * the wire. */
typedef struct muse_engine {
    muse_net_state state;
    bool busy;
    volatile bool cancel;
    char text[MUSE_TEXT_CAP];
    int text_len;
    char reasoning[MUSE_REASON_CAP];
    int reasoning_len;
    char error[320];
    double started, ended;
    int prompt_tokens, completion_tokens;
    muse_tool_event tools[MUSE_MAX_TOOL_EVENTS];
    int tool_count;
    muse_turn turns[MUSE_MAX_TURNS];
    int turn_count;
#ifdef _WIN32
    CRITICAL_SECTION lock;
    bool lock_ready;
#endif
} muse_engine;

static muse_engine g_engine;

static void muse_lock(void) {
#ifdef _WIN32
    if (g_engine.lock_ready) EnterCriticalSection(&g_engine.lock);
#endif
}

static void muse_unlock(void) {
#ifdef _WIN32
    if (g_engine.lock_ready) LeaveCriticalSection(&g_engine.lock);
#endif
}

/* The UI never holds a pointer into the engine: it reads these copies. */
static char g_view_text[MUSE_TEXT_CAP];
static char g_view_reason[MUSE_REASON_CAP];
static muse_tool_event g_view_tools[MUSE_MAX_TOOL_EVENTS];
static cui_source g_view_sources[3];
static char g_view_title[3][72];
static char g_view_url[3][192];

/* The model answers in Markdown; the links in it are the sources it used, so
 * the aside shows exactly what this answer cited. */
static int muse_collect_links(const char *text, cui_source *out, int cap) {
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

typedef struct muse_job {
    muse_llm_config cfg;
    char key[320];
    char messages[24576];          /* the messages array, without the key around it */
    int messages_len;
    char tools[1024];              /* the tools array, empty when there are none */
    bool done;
    bool tool_requested;
    int call_count;
    struct { char id[80]; char name[48]; char args[600]; } calls[MUSE_MAX_CALLS];
} muse_job;

static muse_sb muse_job_sb(muse_job *j) {
    muse_sb b = { j->messages, j->messages_len, (int)sizeof j->messages };
    return b;
}

static void muse_job_flush(muse_job *j, muse_sb *b) {
    j->messages_len = b->len < (int)sizeof j->messages ? b->len : (int)sizeof j->messages - 1;
    j->messages[j->messages_len] = 0;
}

static void muse_job_message(muse_job *j, const char *role, const char *text) {
    muse_sb b = muse_job_sb(j);
    if (j->messages_len) muse_sb_raw(&b, ",", 1);
    muse_sb_puts(&b, "{\"role\":");
    muse_sb_json(&b, role);
    muse_sb_puts(&b, ",\"content\":");
    muse_sb_json(&b, text);
    muse_sb_puts(&b, "}");
    muse_job_flush(j, &b);
}

/* ---- what the model can call ---- */

typedef struct muse_calc { const char *p; bool ok; } muse_calc;

static double muse_calc_expr(muse_calc *c);

static double muse_calc_atom(muse_calc *c) {
    c->p = muse_j_ws(c->p);
    if (*c->p == '(') {
        c->p++;
        double v = muse_calc_expr(c);
        c->p = muse_j_ws(c->p);
        if (*c->p == ')') c->p++;
        return v;
    }
    if (*c->p == '-') { c->p++; return -muse_calc_atom(c); }
    if (*c->p == '+') { c->p++; return muse_calc_atom(c); }
    char *end = NULL;
    double v = strtod(c->p, &end);
    if (!end || end == c->p) { c->ok = false; return 0; }
    c->p = end;
    return v;
}

static double muse_calc_term(muse_calc *c) {
    double v = muse_calc_atom(c);
    for (;;) {
        c->p = muse_j_ws(c->p);
        char op = *c->p;
        if (op != '*' && op != '/' && op != '%') return v;
        c->p++;
        double r = muse_calc_atom(c);
        if (op == '*') v *= r;
        else if (r == 0) { c->ok = false; return 0; }
        else v = op == '/' ? v / r : (double)((long long)v % (long long)r);
    }
}

static double muse_calc_expr(muse_calc *c) {
    double v = muse_calc_term(c);
    for (;;) {
        c->p = muse_j_ws(c->p);
        char op = *c->p;
        if (op != '+' && op != '-') return v;
        c->p++;
        double r = muse_calc_term(c);
        v = op == '+' ? v + r : v - r;
    }
}

/* Runs one tool call the model asked for. The two tools here are local on
 * purpose: an answer that needs arithmetic or the clock gets a real result
 * instead of a plausible one. */
static void muse_run_tool(const char *name, const char *args, char *out, int cap) {
    if (strcmp(name, "calculator") == 0) {
        const char *e = muse_j_field(args, "expression");
        char expr[200];
        muse_j_string(e, expr, sizeof expr);
        muse_calc c = { expr, true };
        double v = muse_calc_expr(&c);
        if (!c.ok) snprintf(out, (size_t)cap, "{\"error\":\"that is not an expression\"}");
        else snprintf(out, (size_t)cap, "{\"expression\":\"%s\",\"result\":%g}", expr, v);
    } else if (strcmp(name, "clock") == 0) {
        time_t now = time(NULL);
        struct tm tmv;
#ifdef _WIN32
        localtime_s(&tmv, &now);
#else
        tmv = *localtime(&now);
#endif
        snprintf(out, (size_t)cap, "{\"local_time\":\"%04d-%02d-%02d %02d:%02d:%02d\"}",
                 tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    } else {
        /* Saying which tools exist is what a model can act on; a bare refusal
         * just makes it try the same name again. */
        snprintf(out, (size_t)cap,
                 "{\"error\":\"no tool called %s in this window\",\"available\":[\"calculator\",\"clock\"]}", name);
    }
}

/* ---- reading the stream ---- */

static void muse_sse_calls(muse_job *job, const char *arr) {
    const char *p = muse_j_first(arr);
    while (p) {
        const char *iv = muse_j_field(p, "index");
        int i = iv ? atoi(iv) : job->call_count;
        if (i < 0 || i >= MUSE_MAX_CALLS) return;
        if (i >= job->call_count) job->call_count = i + 1;
        const char *id = muse_j_field(p, "id");
        if (id && *id == '"') muse_j_string(id, job->calls[i].id, sizeof job->calls[i].id);
        const char *fn = muse_j_field(p, "function");
        if (fn) {
            const char *name = muse_j_field(fn, "name");
            if (name && *name == '"') muse_j_string(name, job->calls[i].name, sizeof job->calls[i].name);
            const char *a = muse_j_field(fn, "arguments");
            if (a && *a == '"') {
                char frag[600];
                muse_j_string(a, frag, sizeof frag);
                int have = (int)strlen(job->calls[i].args);
                if (have < (int)sizeof job->calls[i].args - 1)
                    snprintf(job->calls[i].args + have, sizeof job->calls[i].args - (size_t)have, "%s", frag);
            }
        }
        p = muse_j_ws(muse_j_skip(p));
        if (*p != ',') break;
        p = muse_j_ws(p + 1);
    }
}

static void muse_append(char *buf, int cap, int *len, const char *add) {
    int n = (int)strlen(add);
    int room = cap - *len - 1;
    if (n > room) n = room;
    if (n <= 0) return;
    memcpy(buf + *len, add, (size_t)n);
    *len += n;
    buf[*len] = 0;
}

/* One `data: {...}` object from the stream. */
static void muse_sse_chunk(muse_job *job, const char *raw) {
    const char *err = muse_j_field(raw, "error");
    if (err) {
        char msg[280];
        muse_j_string(muse_j_field(err, "message"), msg, sizeof msg);
        muse_lock();
        snprintf(g_engine.error, sizeof g_engine.error, "%s", msg[0] ? msg : "the provider returned an error");
        muse_unlock();
        job->done = true;
        return;
    }
    const char *usage = muse_j_field(raw, "usage");
    if (usage) {
        const char *pt = muse_j_field(usage, "prompt_tokens");
        const char *ct = muse_j_field(usage, "completion_tokens");
        muse_lock();
        if (pt) g_engine.prompt_tokens = atoi(pt);
        if (ct) g_engine.completion_tokens = atoi(ct);
        muse_unlock();
    }
    const char *choice = muse_j_first(muse_j_field(raw, "choices"));
    if (!choice) return;
    const char *msg = muse_j_field(choice, "message");   /* non streaming */
    const char *delta = muse_j_field(choice, "delta");
    if (!delta && msg) delta = msg;
    if (delta) {
        const char *reason = muse_j_field(delta, "reasoning_content");
        if (reason && *reason == '"') {
            char tmp[4096];
            muse_j_string(reason, tmp, sizeof tmp);
            muse_lock();
            muse_append(g_engine.reasoning, (int)sizeof g_engine.reasoning, &g_engine.reasoning_len, tmp);
            muse_unlock();
        }
        const char *content = muse_j_field(delta, "content");
        if (content && *content == '"') {
            char tmp[4096];
            muse_j_string(content, tmp, sizeof tmp);
            muse_lock();
            muse_append(g_engine.text, (int)sizeof g_engine.text, &g_engine.text_len, tmp);
            if (g_engine.state == MUSE_NET_REQUEST) g_engine.state = MUSE_NET_STREAM;
            muse_unlock();
        }
        const char *tc = muse_j_field(delta, "tool_calls");
        if (tc && *tc == '[') muse_sse_calls(job, tc);
    }
    const char *finish = muse_j_field(choice, "finish_reason");
    if (finish && *finish == '"') {
        char why[32];
        muse_j_string(finish, why, sizeof why);
        if (strcmp(why, "tool_calls") == 0) job->tool_requested = true;
    }
    if (job->call_count > 0) job->tool_requested = true;
}

static void muse_set_error(const char *msg) {
    muse_lock();
    snprintf(g_engine.error, sizeof g_engine.error, "%s", msg);
    g_engine.state = MUSE_NET_FAILED;
    muse_unlock();
}

/* ---- the POST, and the read loop ---- */

#ifdef _WIN32
static const wchar_t *muse_widen(const char *s, wchar_t *out, int cap) {
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap);
    out[cap - 1] = 0;
    return out;
}

/* A WinHTTP error number on its own says nothing to the person reading it, so
 * the ones that actually happen get a sentence that names the cause. */
static const char *muse_net_reason(DWORD code) {
    switch (code) {
    case 12029: return "nothing accepted the connection";
    case 12007: return "that host name does not resolve";
    case 12002: return "it timed out";
    case 12175: case 12169: return "the TLS handshake failed, often a proxy or a self signed certificate";
    case 12006: return "the connection was closed";
    default: return "the connection failed";
    }
}

static bool muse_http(muse_job *job, const char *body, int body_len) {
    wchar_t wurl[512], host[256], path[512], hdr[1600], wkey[400];
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)(sizeof host / sizeof host[0]);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = (DWORD)(sizeof path / sizeof path[0]);
    if (!WinHttpCrackUrl(muse_widen(job->cfg.base_url, wurl, 512), 0, 0, &uc)) {
        muse_set_error("The base URL is not a URL this app can read.");
        return false;
    }
    char host_utf8[256];
    WideCharToMultiByte(CP_UTF8, 0, host, -1, host_utf8, sizeof host_utf8, NULL, NULL);
    host_utf8[sizeof host_utf8 - 1] = 0;
    bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    /* The configured URL is the API root, the way every client spells it;
     * the completions endpoint hangs off it. */
    wchar_t full[600];
    size_t n = wcslen(path);
    while (n > 0 && path[n - 1] == L'/') n--;
    swprintf(full, 600, L"%.*s/chat/completions", (int)n, path);
    swprintf(hdr, 1600, L"Content-Type: application/json\r\nAuthorization: Bearer %s\r\nAccept: text/event-stream\r\n",
             muse_widen(job->key, wkey, 400));
    HINTERNET ses = WinHttpOpen(L"Muse/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { muse_set_error("The HTTP session could not start."); return false; }
    WinHttpSetTimeouts(ses, 15000, 15000, 60000, 120000);
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"POST", full, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             secure ? WINHTTP_FLAG_SECURE : 0)
                        : NULL;
    bool ok = false;
    if (!req) {
        char msg[320];
        snprintf(msg, sizeof msg, "Could not reach %s: %s.", host_utf8, muse_net_reason(GetLastError()));
        muse_set_error(msg);
        goto done;
    }
    if (!WinHttpSendRequest(req, hdr, (DWORD)-1L, (LPVOID)body, (DWORD)body_len, (DWORD)body_len, 0) ||
        !WinHttpReceiveResponse(req, NULL)) {
        char msg[320];
        snprintf(msg, sizeof msg, "Could not reach %s: %s (WinHTTP %lu).", host_utf8, muse_net_reason(GetLastError()),
                 (unsigned long)GetLastError());
        muse_set_error(msg);
        goto done;
    }
    {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        char raw[16384];
        int raw_len = 0;
        bool saw_data = false;
        char line[8192];
        int line_len = 0;
        for (;;) {
            if (g_engine.cancel) break;
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
            char buf[2048];
            DWORD got = 0;
            DWORD want = avail > sizeof buf ? (DWORD)sizeof buf : avail;
            if (!WinHttpReadData(req, buf, want, &got) || got == 0) break;
            for (DWORD i = 0; i < got; i++) {
                char ch = buf[i];
                if (raw_len < (int)sizeof raw - 1) { raw[raw_len++] = ch; raw[raw_len] = 0; }
                if (ch == '\n') {
                    line[line_len] = 0;
                    if (line_len > 5 && memcmp(line, "data:", 5) == 0) {
                        const char *d = line + 5;
                        while (*d == ' ') d++;
                        saw_data = true;
                        if (memcmp(d, "[DONE]", 6) == 0) job->done = true;
                        else muse_sse_chunk(job, d);
                    }
                    line_len = 0;
                    if (job->done) break;
                } else if (ch != '\r' && line_len < (int)sizeof line - 1) {
                    line[line_len++] = ch;
                }
            }
            if (job->done) break;
        }
        if (status >= 400) {
            char msg[300], why[240];
            const char *err = muse_j_field(raw, "error");
            why[0] = 0;
            if (err) muse_j_string(muse_j_field(err, "message"), why, sizeof why);
            if (!why[0]) {
                /* No error object: the first line of the body is all there is,
                 * and a gateway's HTML is still better than nothing. */
                int k = 0;
                for (const char *p = muse_j_ws(raw); *p && k < (int)sizeof why - 1 && *p != '\n'; p++)
                    why[k++] = (*p == '\r' || *p == '<' || *p == '>') ? ' ' : *p;
                why[k] = 0;
            }
            snprintf(msg, sizeof msg, "The provider said HTTP %lu: %s", (unsigned long)status,
                     why[0] ? why : "no message");
            muse_set_error(msg);
            goto done;
        }
        if (!saw_data && raw_len > 0) {
            /* not a stream: the whole body is the one and only chunk */
            const char *err = muse_j_field(raw, "error");
            if (err) {
                char why[240], msg[280];
                muse_j_string(muse_j_field(err, "message"), why, sizeof why);
                snprintf(msg, sizeof msg, "The provider returned an error: %s", why[0] ? why : "no message");
                muse_set_error(msg);
                goto done;
            }
            const char *jbody = strchr(raw, '{');
            if (jbody) muse_sse_chunk(job, jbody);
        }
        ok = true;
    }
done:
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return ok;
}
#else
static bool muse_http(muse_job *job, const char *body, int body_len) {
    (void)job;
    (void)body;
    (void)body_len;
    muse_set_error("This example talks to a provider with WinHTTP, so the real "
                   "model is Windows only; the scripted one answers anywhere.");
    return false;
}
#endif

/* ---- the worker: request, then every tool round, then done ---- */

/* Call with the lock held. The transcript keeps the last few turns; the request
 * is built from the same list, so what the window shows is what was sent. */
static void muse_turn_push(bool mine, const char *text) {
    if (!text || !text[0]) return;
    if (g_engine.turn_count >= MUSE_MAX_TURNS) {
        memmove(&g_engine.turns[0], &g_engine.turns[1], sizeof g_engine.turns[0] * (MUSE_MAX_TURNS - 1));
        g_engine.turn_count = MUSE_MAX_TURNS - 1;
    }
    muse_turn *t = &g_engine.turns[g_engine.turn_count++];
    t->mine = mine;
    size_t n = strlen(text);
    if (n > MUSE_TURN_CAP - 1) n = MUSE_TURN_CAP - 1;
    memcpy(t->text, text, n);
    t->text[n] = 0;
}

static void muse_tool_event_add(const char *name, const char *args, const char *result, float seconds, bool running,
                                bool failed) {
    muse_lock();
    if (g_engine.tool_count < MUSE_MAX_TOOL_EVENTS) {
        muse_tool_event *e = &g_engine.tools[g_engine.tool_count++];
        snprintf(e->name, sizeof e->name, "%s", name);
        snprintf(e->args, sizeof e->args, "%s", args);
        snprintf(e->result, sizeof e->result, "%s", result);
        e->seconds = seconds;
        e->running = running;
        e->failed = failed;
    }
    muse_unlock();
}

#ifdef _WIN32
static DWORD WINAPI muse_worker(LPVOID param) {
    muse_job *job = param;
    for (int round = 0; round < 4 && !g_engine.cancel; round++) {
        job->done = false;
        job->tool_requested = false;
        job->call_count = 0;
        memset(job->calls, 0, sizeof job->calls);
        /* After a tool round the state has to go back to "waiting", or the
         * window would keep saying a tool is running while the answer streams.
         * Text the model wrote before asking for the tool stays, after a break. */
        muse_lock();
        if (round > 0 && g_engine.text_len > 0)
            muse_append(g_engine.text, (int)sizeof g_engine.text, &g_engine.text_len, "\n\n");
        g_engine.state = MUSE_NET_REQUEST;
        muse_unlock();
        static char body[36864];
        muse_sb b = { body, 0, (int)sizeof body };
        muse_sb_puts(&b, "{\"model\":");
        muse_sb_json(&b, job->cfg.model);
        muse_sb_printf(&b, ",\"stream\":%s", job->cfg.stream ? "true" : "false");
        /* Without this the provider sends no usage while streaming, and the
         * context meter would have nothing real to show. */
        if (job->cfg.stream) muse_sb_puts(&b, ",\"stream_options\":{\"include_usage\":true}");
        muse_sb_printf(&b, ",\"temperature\":%.2f,\"max_tokens\":%d", (double)job->cfg.temperature, job->cfg.max_tokens);
        muse_sb_puts(&b, ",\"messages\":[");
        muse_sb_raw(&b, job->messages, job->messages_len);
        muse_sb_puts(&b, "]");
        if (job->tools[0]) {
            muse_sb_puts(&b, ",\"tools\":[");
            muse_sb_puts(&b, job->tools);
            muse_sb_puts(&b, "]");
        }
        muse_sb_puts(&b, "}");
        if (!muse_http(job, body, b.len)) break;
        if (g_engine.cancel) break;
        if (job->call_count == 0 || !job->tool_requested) break;
        /* The model asked for a tool: run it, tell it the result, ask again. */
        muse_lock();
        g_engine.state = MUSE_NET_TOOL;
        char answer[MUSE_TEXT_CAP];
        snprintf(answer, sizeof answer, "%s", g_engine.text);
        muse_unlock();
        muse_sb m = muse_job_sb(job);
        muse_sb_puts(&m, ",{\"role\":\"assistant\",\"content\":");
        muse_sb_json(&m, answer);
        muse_sb_puts(&m, ",\"tool_calls\":[");
        for (int i = 0; i < job->call_count; i++) {
            if (i) muse_sb_raw(&m, ",", 1);
            muse_sb_puts(&m, "{\"id\":");
            muse_sb_json(&m, job->calls[i].id[0] ? job->calls[i].id : "call_0");
            muse_sb_puts(&m, ",\"type\":\"function\",\"function\":{\"name\":");
            muse_sb_json(&m, job->calls[i].name);
            muse_sb_puts(&m, ",\"arguments\":");
            muse_sb_json(&m, job->calls[i].args[0] ? job->calls[i].args : "{}");
            muse_sb_puts(&m, "}}");
        }
        muse_sb_puts(&m, "]}");
        for (int i = 0; i < job->call_count; i++) {
            char result[512];
            LARGE_INTEGER t0, t1, freq;
            QueryPerformanceCounter(&t0);
            QueryPerformanceFrequency(&freq);
            muse_run_tool(job->calls[i].name, job->calls[i].args, result, sizeof result);
            QueryPerformanceCounter(&t1);
            float secs = (float)((double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart);
            /* A tool that answered with an error is marked as one, so the card
             * cannot show a green tick over a refusal. */
            bool bad = strncmp(muse_j_ws(result), "{\"error\"", 8) == 0;
            muse_tool_event_add(job->calls[i].name, job->calls[i].args, result, secs, false, bad);
            muse_sb_puts(&m, ",{\"role\":\"tool\",\"tool_call_id\":");
            muse_sb_json(&m, job->calls[i].id[0] ? job->calls[i].id : "call_0");
            muse_sb_puts(&m, ",\"content\":");
            muse_sb_json(&m, result);
            muse_sb_puts(&m, "}");
        }
        muse_job_flush(job, &m);
    }
    muse_lock();
    if (g_engine.cancel) g_engine.state = MUSE_NET_STOPPED;
    else if (g_engine.state != MUSE_NET_FAILED) g_engine.state = MUSE_NET_DONE;
    g_engine.busy = false;
    g_engine.ended = 0;
    muse_unlock();
    free(job);
    return 0;
}
#endif

/* Builds the request from the conversation and starts the worker. */
static bool muse_llm_start(muse_kernel *k, double now) {
    const char *key = muse_llm_key();
    if (!key[0] || g_engine.busy) return false;
    muse_job *job = (muse_job *)calloc(1, sizeof *job);
    if (!job) return false;
    job->cfg = g_llm;
    snprintf(job->key, sizeof job->key, "%s", key);
    /* The system prompt is what the plugins declared, then the user's line. */
    char sys[4096];
    muse_sb sb = { sys, 0, (int)sizeof sys };
    for (int i = 0; i < k->prompt_count; i++) {
        muse_sb_puts(&sb, k->prompts[i].text);
        muse_sb_raw(&sb, "\n", 1);
    }
    muse_sb_puts(&sb, g_llm.extra_system);
    muse_job_message(job, "system", sys);
    /* The transcript is the conversation: the turn already on screen, then
     * every turn since, with the question that is being asked now last. */
    muse_lock();
    if (k->app->reask && g_engine.turn_count > 0 && g_engine.turns[g_engine.turn_count - 1].mine) {
        g_engine.turn_count--;                 /* the same question, asked again */
    } else if (g_engine.state != MUSE_NET_IDLE && g_engine.text_len > 0) {
        muse_turn_push(false, g_engine.text);  /* the last answer becomes history */
    }
    k->app->reask = false;
    muse_turn_push(true, k->app->asked);
    muse_turn turns[MUSE_MAX_TURNS];
    int turn_count = g_engine.turn_count;
    memcpy(turns, g_engine.turns, sizeof turns);
    muse_unlock();
    muse_job_message(job, "user", "Why do immediate mode toolkits feel so fast? Cite a few sources.");
    muse_job_message(job, "assistant", muse_answer_text);
    for (int i = 0; i < turn_count; i++)
        muse_job_message(job, turns[i].mine ? "user" : "assistant", turns[i].text);
    {
        muse_sb tb = { job->tools, 0, (int)sizeof job->tools };
        for (int i = 0; i < k->tool_count; i++) {
            if (i) muse_sb_raw(&tb, ",", 1);
            muse_sb_puts(&tb, "{\"type\":\"function\",\"function\":{\"name\":");
            muse_sb_json(&tb, k->tools[i].name);
            muse_sb_puts(&tb, ",\"description\":");
            muse_sb_json(&tb, k->tools[i].description);
            muse_sb_puts(&tb, ",\"parameters\":");
            muse_sb_puts(&tb, k->tools[i].params[0] ? k->tools[i].params : "{\"type\":\"object\",\"properties\":{}}");
            muse_sb_puts(&tb, "}}");
        }
    }
    muse_lock();
    g_engine.state = MUSE_NET_REQUEST;
    g_engine.busy = true;
    g_engine.cancel = false;
    g_engine.text_len = 0;
    g_engine.text[0] = 0;
    g_engine.reasoning_len = 0;
    g_engine.reasoning[0] = 0;
    g_engine.error[0] = 0;
    g_engine.tool_count = 0;
    g_engine.prompt_tokens = g_engine.completion_tokens = 0;
    g_engine.started = now;
    muse_unlock();
#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, muse_worker, job, 0, NULL);
    if (!th) {
        free(job);
        muse_set_error("The request thread could not start.");
        muse_lock();
        g_engine.busy = false;
        muse_unlock();
        return false;
    }
    CloseHandle(th);
    return true;
#else
    free(job);
    muse_lock();
    g_engine.busy = false;
    muse_unlock();
    muse_set_error("This example talks to a provider with WinHTTP, so the real model is Windows only.");
    return false;
#endif
}

static void muse_llm_cancel(void) {
    muse_lock();
    if (g_engine.busy) g_engine.cancel = true;
    muse_unlock();
}

/* ------------------------------------------------------------------------ */
/* topbar: the title and the way into the plugin manager                    */
/* ------------------------------------------------------------------------ */

/* The top edge names the conversation that is open, the way the harness's
 * conversation header does, and carries the way into the plugin manager. */
static void topbar_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    bool live = muse_llm_key()[0] != 0;
    const muse_chat_row *rows = app->chat < MUSE_CHATS_TODAY
                                    ? &muse_chats_today[app->chat]
                                    : &muse_chats_week[app->chat - MUSE_CHATS_TODAY];
    cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 10, .gap = 10, .align = CUI_ALIGN_CENTER) {
        cui_text(ui, rows->title, .font = CUI_FONT_MEDIUM, .size = 14.5f, .nowrap = true);
        if (live) cui_badge(ui, "live", .tone = CUI_TONE_SUCCESS, .size = CUI_SIZE_SM, .dot = true);
        cui_spacer(ui);
        if (cui_icon_button(ui, CUI_ICON_SETTINGS, .tooltip = live ? "Model settings" : "Connect a model")) app->settings_open = true;
        if (cui_button(ui, "Plugins", .icon = CUI_ICON_LAYERS, .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM)) app->plugins_open = true;
    }
}

static void topbar_apply(muse_ctx *c) { muse_add_draw(c, MUSE_SLOT_TOPBAR, 0, topbar_draw); }

static const muse_plugin p_topbar = {
    .id = "topbar", .inject = "ui chat", .description = "The title bar and the way into the plugin manager.",
    .apply = topbar_apply,
};

/* ------------------------------------------------------------------------ */
/* sidebar: the brand, New chat, the chat list, the settings seat           */
/* ------------------------------------------------------------------------ */

/* A column and a rail show the same things: the rail drops the text and keeps
 * the controls, which is all a narrow window has room for. */
static void chat_new(muse_app *app) {
    app->asked_once = false;
    app->started = -1;
    app->settle = 0;
    app->draft[0] = 0;
}

/* The search box narrows the list the way the harness's session search does:
 * a substring of the title, case ignored. */
static bool chat_matches(const muse_app *app, const char *title) {
    if (!app->filter[0]) return true;
    char hay[128], needle[64];
    size_t n = 0;
    for (const char *p = title; *p && n + 1 < sizeof hay; p++) hay[n++] = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    hay[n] = 0;
    n = 0;
    for (const char *p = app->filter; *p && n + 1 < sizeof needle; p++) needle[n++] = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    needle[n] = 0;
    return strstr(hay, needle) != NULL;
}

static int chats_draw(cui_ctx *ui, muse_app *app) {
    int any = 0;
    int index = 0;
    for (int group = 0; group < 2; group++) {
        const muse_chat_row *rows = group == 0 ? muse_chats_today : muse_chats_week;
        int count = group == 0 ? MUSE_CHATS_TODAY : MUSE_CHATS_WEEK;
        int shown = 0;
        for (int i = 0; i < count; i++)
            if (chat_matches(app, rows[i].title)) shown++;
        if (!shown) { index += count; continue; }
        cui_nav_section(ui, group == 0 ? "Today" : "Previous 7 days");
        for (int i = 0; i < count; i++, index++) {
            if (!chat_matches(app, rows[i].title)) continue;
            any++;
            cui_push_id_int(ui, index);
            if (cui_list_item(ui, rows[i].title, .icon = CUI_ICON_MESSAGE_SQUARE, .trailing = rows[i].ago,
                              .selected = app->chat == index)) {
                app->chat = index;
                app->drawer = false;
            }
            cui_pop_id(ui);
        }
    }
    if (!any) cui_text(ui, "No chat matches that.", .size = 12.5f, .color = CUI_COLOR_TEXT_MUTED);
    return any;
}

static void sidebar_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    bool live = muse_llm_key()[0] != 0;
    cui_push_id(ui, "sidebar");
    if (app->rail) {
        /* 56pt rail: the mark expands the column, then the controls only. */
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
            if (cui_icon_button(ui, CUI_ICON_LAYERS, .tooltip = "Muse: expand the sidebar", .shortcut = "Ctrl B"))
                app->rail = false;
            cui_separator(ui);
            if (cui_icon_button(ui, CUI_ICON_SQUARE_PEN, .tooltip = "New chat", .shortcut = "Ctrl N")) chat_new(app);
            if (cui_icon_button(ui, CUI_ICON_SEARCH, .tooltip = "Search chats")) app->rail = false;
            for (int i = 0; i < MUSE_CHATS_TODAY && i < 3; i++) {
                cui_push_id_int(ui, i);
                if (cui_icon_button(ui, CUI_ICON_MESSAGE_SQUARE, .tooltip = muse_chats_today[i].title,
                                    .color = app->chat == i ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_SECONDARY))
                    app->chat = i;
                cui_pop_id(ui);
            }
            cui_spacer(ui);
            if (cui_icon_button(ui, CUI_ICON_SETTINGS, .tooltip = live ? "Model settings" : "Connect a model")) app->settings_open = true;
            cui_avatar(ui, "Mara Quinn", .size = 28);
        }
        cui_pop_id(ui);
        return;
    }
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 4) {
        /* The brand row: the mark and the name, then the collapse control. */
        cui_row(ui, .gap = 8, .pad_x = 4, .pad_top = 2, .pad_bottom = 8, .align = CUI_ALIGN_CENTER) {
            cui_box(ui, .width = CUI_PX(26), .height = CUI_PX(26), .radius = 8, .bg = CUI_COLOR_ACCENT, .dir = CUI_STACK,
                    .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
                cui_text(ui, "M", .font = CUI_FONT_DISPLAY, .size = 15, .color = CUI_COLOR_ACCENT_FOREGROUND, .line_height = 1.0f);
            }
            cui_text(ui, "Muse", .font = CUI_FONT_MEDIUM, .size = 14.5f, .width = CUI_FILL, .nowrap = true);
            if (cui_icon_button(ui, CUI_ICON_PANEL_LEFT, .size = CUI_SIZE_SM, .tooltip = "Collapse sidebar",
                                .shortcut = "Ctrl B"))
                app->rail = true;
        }
        if (cui_button(ui, "New chat", .icon = CUI_ICON_SQUARE_PEN, .variant = CUI_BUTTON_SECONDARY,
                       .size = CUI_SIZE_SM, .full_width = true, .shortcut = "Ctrl N"))
            chat_new(app);
        cui_search(ui, "chats-filter", app->filter, sizeof app->filter, .placeholder = "Search chats",
                   .icon = CUI_ICON_SEARCH, .size = CUI_SIZE_SM, .clearable = true);
        cui_box(ui, .height = CUI_PX(2)) {}
        /* The list is the only part that scrolls, so the seat below never moves. */
        cui_scroll(ui, .id = "chats", .width = CUI_FILL, .height = CUI_FILL, .fade_edges = true) {
            cui_column(ui, .width = CUI_FILL, .gap = 2) { chats_draw(ui, app); }
        }
        /* Bottom-pinned: usage, then the settings seat, then the account. */
        cui_separator(ui);
        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 2) {
            cui_icon(ui, CUI_ICON_ZAP, 13, CUI_COLOR_ACCENT);
            cui_text(ui, "4,210 of 10,000 this month", .size = 11.5f, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
        }
        cui_progress(ui, 0.42f, .height = 5);
        if (cui_list_item(ui, "Settings", .icon = CUI_ICON_SETTINGS, .trailing = "Ctrl ,"))
            app->settings_open = true;
        cui_user_menu(ui, "Mara Quinn", .detail = "mara@muse.dev", .status = "online") {
            cui_menu_item(ui, "Settings", .icon = CUI_ICON_SETTINGS);
            cui_menu_item(ui, "Keyboard shortcuts", .icon = CUI_ICON_KEYBOARD);
            cui_menu_separator(ui);
            cui_menu_item(ui, "Log out", .icon = CUI_ICON_LOG_OUT);
        }
    }
    cui_pop_id(ui);
}

static void sidebar_apply(muse_ctx *c) { muse_add_draw(c, MUSE_SLOT_SIDEBAR, 0, sidebar_draw); }

static const muse_plugin p_sidebar = {
    .id = "sidebar", .inject = "ui chat", .description = "The left column: the brand, the chat list and the account.",
    .apply = sidebar_apply,
};

/* ------------------------------------------------------------------------ */
/* rightbar: the docked column on the right                                 */
/* ------------------------------------------------------------------------ */

/* Which panes are showing is window state, not plugin state: a pane that was
 * closed stays registered, so the add menu and the guide are its way back. */
static bool tab_showing(const muse_app *app, const muse_right_tab *t) {
    for (int i = 0; i < app->aside_hidden_count; i++)
        if (strcmp(app->aside_hidden[i], t->id) == 0) return false;
    return true;
}

static void tab_show(muse_app *app, const muse_right_tab *t) {
    for (int i = 0; i < app->aside_hidden_count; i++) {
        if (strcmp(app->aside_hidden[i], t->id) != 0) continue;
        memmove(app->aside_hidden[i], app->aside_hidden[i + 1],
                sizeof app->aside_hidden[0] * (size_t)(app->aside_hidden_count - i - 1));
        app->aside_hidden_count--;
        break;
    }
    app->aside_active = t->id;
    app->aside_open = true;
    app->aside_guide = false;
}

/* Closing the last pane closes the column, as it does in the harness: there is
 * never an empty pane to look at, and expanding again seeds the guide. */
static void tab_hide(muse_app *app, muse_kernel *k, const muse_right_tab *t) {
    int showing = 0;
    for (int i = 0; i < k->tab_count; i++) showing += tab_showing(app, &k->tabs[i]);
    if (showing <= 1) {
        app->aside_open = false;
        app->aside_guide = true;
        return;
    }
    if (app->aside_hidden_count < MUSE_MAX_TABS)
        snprintf(app->aside_hidden[app->aside_hidden_count++], sizeof app->aside_hidden[0], "%s", t->id);
    if (app->aside_active && strcmp(app->aside_active, t->id) == 0) app->aside_active = NULL;
}

static const muse_right_tab *tab_active(muse_kernel *k, muse_app *app) {
    if (app->aside_guide) return NULL;
    if (app->aside_active && app->aside_active[0])
        for (int i = 0; i < k->tab_count; i++)
            if (strcmp(k->tabs[i].id, app->aside_active) == 0 && tab_showing(app, &k->tabs[i])) return &k->tabs[i];
    app->aside_active = NULL;
    for (int i = 0; i < k->tab_count; i++)
        if (tab_showing(app, &k->tabs[i])) return &k->tabs[i];
    return NULL;
}

/* The guide: what this column can show, as one card per registered pane type.
 * It is the default page, exactly as the harness seeds a fresh surface. */
static void guide_draw(cui_ctx *ui, muse_ctx *c) {
    muse_kernel *k = c->k;
    muse_app *app = k->app;
    cui_column(ui, .width = CUI_FILL, .gap = 8) {
        cui_text(ui, "Open a pane", .font = CUI_FONT_MEDIUM, .size = 13.5f);
        cui_text(ui, "Every pane here is a plugin. One you close keeps its card here.",
                 .size = 12.5f, .color = CUI_COLOR_TEXT_SECONDARY);
        cui_box(ui, .height = CUI_PX(2)) {}
        for (int i = 0; i < k->tab_count; i++) {
            const muse_right_tab *t = &k->tabs[i];
            bool showing = tab_showing(app, t);
            cui_push_id(ui, t->id);
            if (cui_list_item(ui, t->title, .icon = t->icon, .subtitle = t->detail,
                              .trailing = showing ? "Showing" : "Open")) {
                tab_show(app, t);
            }
            cui_pop_id(ui);
        }
        if (k->tab_count == 0)
            cui_text(ui, "No plugin registered a pane. Turn one on in the plugin manager.",
                     .size = 12.5f, .color = CUI_COLOR_TEXT_SECONDARY);
    }
}

static void rightbar_draw(cui_ctx *ui, muse_ctx *c) {
    muse_kernel *k = c->k;
    muse_app *app = k->app;
    cui_push_id(ui, "rightbar");
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
        /* The strip is the panel's whole top edge: no header row under it. */
        cui_row(ui, .width = CUI_FILL, .gap = 2, .align = CUI_ALIGN_CENTER,
                .pad_x = 8, .pad_y = 6) {
            const muse_right_tab *front = tab_active(k, app);
            /* The chips give way first, so the panel controls never move: a chip
             * in the background is its glyph, the one in front carries its name. */
            for (int i = 0; i < k->tab_count; i++) {
                const muse_right_tab *t = &k->tabs[i];
                if (!tab_showing(app, t)) continue;
                cui_push_id(ui, t->id);
                if (front == t) {
                    if (cui_button(ui, t->title, .icon = t->icon, .size = CUI_SIZE_SM, .variant = CUI_BUTTON_SECONDARY))
                        tab_show(app, t);
                    /* The close control sits beside the name it closes. */
                    char tip[64];
                    snprintf(tip, sizeof tip, "Close %s", t->title);
                    if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = tip)) tab_hide(app, k, t);
                } else if (cui_icon_button(ui, t->icon ? t->icon : CUI_ICON_FILE, .size = CUI_SIZE_SM,
                                           .tooltip = t->title, .color = CUI_COLOR_TEXT_SECONDARY)) {
                    tab_show(app, t);
                }
                cui_pop_id(ui);
            }
            cui_spacer(ui);
            cui_menu(ui, "Add a pane", .icon_only = true, .icon = CUI_ICON_PLUS) {
                int closed = 0;
                for (int i = 0; i < k->tab_count; i++) {
                    const muse_right_tab *t = &k->tabs[i];
                    if (tab_showing(app, t)) continue;
                    closed++;
                    if (cui_menu_item(ui, t->title, .icon = t->icon)) tab_show(app, t);
                }
                if (closed == 0) cui_menu_label(ui, "Every pane is already open");
                cui_menu_separator(ui);
                if (cui_menu_item(ui, "Guide", .icon = CUI_ICON_LIST)) {
                    app->aside_guide = true;
                    app->aside_open = true;
                }
            }
            /* Below 1180 there is no room to dock, so the switch is the way back
             * to the conversation instead of a presentation change. */
            bool can_dock = cui_viewport_size(ui).x >= 1180.0f;
            if (cui_icon_button(ui, CUI_ICON_MAXIMIZE_2, .size = CUI_SIZE_SM,
                                .tooltip = !can_dock ? "Back to the conversation" : app->aside_full ? "Dock the column" : "Fullscreen",
                                .color = app->aside_full && can_dock ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_SECONDARY)) {
                if (can_dock) app->aside_full = !app->aside_full;
                else app->aside_open = false;
            }
            if (cui_icon_button(ui, CUI_ICON_PANEL_LEFT, .size = CUI_SIZE_SM, .tooltip = "Hide sidebar",
                                .shortcut = "Ctrl B"))
                app->aside_open = false;
        }
        cui_separator(ui);
        cui_scroll(ui, .id = "aside", .width = CUI_FILL, .height = CUI_FILL, .fade_edges = true) {
            /* A reading width, so a fullscreen pane does not set 1300pt lines. */
            cui_column(ui, .width = CUI_FILL, .max_width = 760, .pad = 14, .gap = 12) {
                const muse_right_tab *front = tab_active(k, app);
                if (front && front->draw) front->draw(ui, c);
                else guide_draw(ui, c);
            }
        }
    }
    cui_pop_id(ui);
}

/* The way back in while the column is hidden: one button in the conversation
 * header's corner, the collapse glyph mirrored by its tooltip. */
static void rightbar_head_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    bool hidden = !app->aside_open || app->narrow;
    if (!hidden) return;
    if (cui_icon_button(ui, CUI_ICON_PANEL_LEFT, .tooltip = "Show sidebar", .shortcut = "Ctrl B")) {
        app->aside_open = true;
        app->aside_full = app->narrow;   /* narrow windows open it fullscreen */
    }
}

static void rightbar_apply(muse_ctx *c) {
    muse_add_draw(c, MUSE_SLOT_ASIDE, 0, rightbar_draw);
    muse_add_draw(c, MUSE_SLOT_CHAT_TOOLS, 0, rightbar_head_draw);
}

static const muse_plugin p_rightbar = {
    .id = "rightbar", .inject = "ui chat",
    .description = "The docked column on the right: the pane strip, the guide and the panel controls.",
    .apply = rightbar_apply,
};

/* ------------------------------------------------------------------------ */
/* models: the model chip, the context meter and the share button           */
/* ------------------------------------------------------------------------ */

static void models_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    bool live = muse_llm_key()[0] != 0;
    cui_push_id(ui, "models");
    cui_row(ui, .width = CUI_FILL, .pad_x = app->narrow ? 12 : 20, .pad_y = 12, .gap = app->narrow ? 6 : 10, .align = CUI_ALIGN_CENTER) {
        if (app->narrow && cui_icon_button(ui, CUI_ICON_MENU, .tooltip = "Chats")) app->drawer = true;
        /* The chip names the model that answers and opens its settings, which
         * is the one place the base URL and the key live. */
        if (cui_button(ui, g_llm.model, .icon = live ? CUI_ICON_ZAP : CUI_ICON_SPARKLES, .variant = CUI_BUTTON_GHOST,
                       .size = CUI_SIZE_SM, .tooltip = live ? "Model settings" : "Connect a model"))
            app->settings_open = true;
        /* Whatever else belongs at the end of this row: the right panel's
         * reopen control, contributed by the plugin that owns the panel. */
        muse_draw_slot(ui, c->k, MUSE_SLOT_CHAT_TOOLS);
        cui_spacer(ui);
        /* Real usage when an answer came back, the demo's numbers until then. */
        static const cui_viz_item demo[] = { { "Instructions", 3200 }, { "Files", 41800 }, { "Messages", 68400 } };
        int used = g_engine.prompt_tokens + g_engine.completion_tokens;
        if (used > 0 && g_llm.context_window > 0) {
            cui_viz_item one[] = { { "Messages", (float)used } };
            cui_context_meter(ui, "ctx", (float)used, (float)g_llm.context_window, .parts = one, .part_count = 1);
        } else {
            cui_context_meter(ui, "ctx", 113400, 200000, .parts = demo, .part_count = 3);
        }
        if (app->narrow) cui_icon_button(ui, CUI_ICON_SHARE_2, .tooltip = "Share");
        else cui_button(ui, "Share", .icon = CUI_ICON_SHARE_2, .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM);
    }
    cui_pop_id(ui);
}

static void models_apply(muse_ctx *c) { muse_add_draw(c, MUSE_SLOT_CHAT_HEAD, 0, models_draw); }

static const muse_plugin p_models = {
    .id = "models", .inject = "ui chat", .description = "The model chip, the context meter and the share button.",
    .apply = models_apply,
};

/* ------------------------------------------------------------------------ */
/* conversation: the messages, and what a reply looks like as it arrives    */
/* ------------------------------------------------------------------------ */

/* The turn already on screen when the window opens. It is the conversation's
 * own history, not something a provider generated, so it is drawn as data. */
static void seed_answer(cui_ctx *ui, muse_app *app) {
    cui_reasoning(ui, "think", .thinking = false, .seconds = 6) {
        cui_text(ui, "This is about perceived speed. Two parts: how little work a frame does, and how fast input reaches the screen.",
                 .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
        cui_text(ui, "Find sources on retained against immediate mode, text rendering cost and interface motion.",
                 .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
    }
    cui_tool_call(ui, "search", "web_search", .icon = CUI_ICON_GLOBE, .detail = "immediate mode gui performance",
                  .status = CUI_TASK_DONE, .seconds = 1.4f,
                  .input = "{\"query\": \"immediate mode gui performance\", \"limit\": 5}",
                  .output = "{\"results\": 3, \"took_ms\": 1380}");
    cui_text(ui, muse_answer_text, .size = 15);
    cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
        for (int k = 0; k < 3; k++) cui_citation(ui, k + 1, &muse_sources[k]);
    }
    cui_source_list(ui, "sources-seed", muse_sources, 3);
    cui_response_actions(ui, "actions-seed", .copy_text = muse_answer_text, .vote = &app->vote);
}

/* One answer. `live` is the turn being asked now: it goes through the
 * responder plugins, which either script it or stream it from a model. */
static void answer_block(cui_ctx *ui, muse_ctx *c, float t, bool live) {
    muse_app *app = c->k->app;
    if (!live) {
        seed_answer(ui, app);
        return;
    }
    muse_reply reply;
    if (!muse_generate(ui, c->k, &reply)) {
        cui_card(ui, .pad = 14, .gap = 8) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, CUI_ICON_TRIANGLE_ALERT, 15, CUI_COLOR_WARNING);
                cui_text(ui, "No responder plugin is enabled.", .font = CUI_FONT_MEDIUM, .size = 13.5f, .width = CUI_FILL);
            }
            cui_text(ui, "The conversation asked through the generate hook and nothing answered. Turn `llm` or `mock-llm` back on in the plugin manager.",
                     .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_button(ui, "Open plugins", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_OUTLINE)) app->plugins_open = true;
        }
        return;
    }
    /* A provider that failed says so where the answer would be, with the two
     * things that fix it: the settings, and asking again. */
    if (reply.failed) {
        cui_card(ui, .pad = 14, .gap = 8) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, CUI_ICON_TRIANGLE_ALERT, 15, CUI_COLOR_WARNING);
                cui_text(ui, "The model did not answer.", .font = CUI_FONT_MEDIUM, .size = 13.5f, .width = CUI_FILL);
            }
            cui_text(ui, reply.error && reply.error[0] ? reply.error : "No message came back.",
                     .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_row(ui, .gap = 8) {
                if (cui_button(ui, "Open settings", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_OUTLINE)) app->settings_open = true;
                if (cui_button(ui, "Try again", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_OUTLINE))
                    app->started = cui_time(ui), app->reask = true, muse_llm_start(c->k, cui_time(ui));
            }
        }
        return;
    }
    bool streaming = reply.streaming;
    bool have_text = reply.answer && reply.answer[0] != 0;
    bool thinking = reply.live_text ? (streaming && !have_text) : (t < reply.think_at);
    bool have_reasoning = reply.reasoning && reply.reasoning[0] != 0;
    /* Reasoning is drawn when there is some. The scripted reply always has;
     * a model only when it returns reasoning_content. */
    if (have_reasoning || !reply.live_text) {
        cui_reasoning(ui, "think", .thinking = thinking,
                      .seconds = reply.live_text ? (float)(cui_time(ui) - (g_engine.started > 0 ? g_engine.started : cui_time(ui)))
                                                 : (thinking ? t : reply.think_at)) {
            if (have_reasoning) cui_text(ui, reply.reasoning, .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
            else {
                cui_text(ui, "This is about perceived speed. Two parts: how little work a frame does, and how fast input reaches the screen.",
                         .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
                cui_text(ui, "Find sources on retained against immediate mode, text rendering cost and interface motion.",
                         .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
            }
        }
    }
    /* Tool calls the model actually made, with what the tool actually said. */
    if (reply.tool_count > 0) {
        for (int i = 0; i < reply.tool_count; i++) {
            const muse_tool_event *e = &reply.tools[i];
            cui_tool_call(ui, e->name, e->name, .icon = CUI_ICON_TERMINAL, .detail = e->args,
                          .status = e->failed ? CUI_TASK_FAILED : e->running ? CUI_TASK_RUNNING : CUI_TASK_DONE,
                          .seconds = e->running ? 0.0f : e->seconds, .input = e->args, .output = e->result);
        }
    } else if (!reply.live_text && (!live || t > reply.tool_at)) {
        cui_task_status st = live && t < reply.tool_done_at ? CUI_TASK_RUNNING : CUI_TASK_DONE;
        cui_tool_call(ui, "search", "web_search", .icon = CUI_ICON_GLOBE, .detail = "immediate mode gui performance", .status = st,
                      .seconds = st == CUI_TASK_DONE ? 1.4f : t - reply.tool_at,
                      .input = "{\"query\": \"immediate mode gui performance\", \"limit\": 5}",
                      .output = "{\"results\": 3, \"took_ms\": 1380}");
    }
    if (reply.live_text) {
        if (have_text) cui_markdown(ui, "answer", reply.answer, .size = 15, .streaming = streaming);
        if (streaming) {
            cui_agent_status(ui, have_text ? "Writing" : "Waiting for the first token", .status = CUI_TASK_RUNNING,
                             .seconds = (float)(cui_time(ui) - (g_engine.started > 0 ? g_engine.started : cui_time(ui))));
        } else if (reply.stopped && !have_text) {
            cui_agent_status(ui, "Stopped", .status = CUI_TASK_DONE);
        } else if (have_text) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                for (int k = 0; k < reply.source_count && k < 3; k++) cui_citation(ui, k + 1, &reply.sources[k]);
            }
            cui_source_list(ui, "sources", reply.sources, reply.source_count);
            int act = cui_response_actions(ui, "actions", .copy_text = reply.answer, .vote = &app->vote);
            if (act & CUI_RESPONSE_REGENERATE) app->started = cui_time(ui), app->reask = true, muse_llm_start(c->k, cui_time(ui));
            if (act & CUI_RESPONSE_SHARE) cui_toast(ui, "Link copied", .tone = CUI_TONE_SUCCESS);
        }
        return;
    }
    if (live && t > reply.think_at && t < reply.answer_at)
        cui_agent_status(ui, "Reading 3 sources", .status = CUI_TASK_RUNNING, .seconds = t - reply.think_at);
    if (!live || t > reply.answer_at) {
        if (live) cui_typewriter(ui, "answer", reply.answer, .size = 15, .speed = 140, .caret = true);
        else cui_text(ui, reply.answer, .size = 15);
        if (!live || t > reply.cite_at) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                for (int k = 0; k < reply.source_count && k < 3; k++) cui_citation(ui, k + 1, &reply.sources[k]);
            }
            cui_source_list(ui, "sources", reply.sources, reply.source_count);
            int act = cui_response_actions(ui, "actions", .copy_text = reply.answer, .vote = &app->vote);
            if (act & CUI_RESPONSE_REGENERATE) app->started = cui_time(ui);
            if (act & CUI_RESPONSE_SHARE) cui_toast(ui, "Link copied", .tone = CUI_TONE_SUCCESS);
        }
    }
}

static void conversation_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    double now = cui_time(ui);
    float t = app->started >= 0 ? (float)(now - app->started) : 99;
    cui_push_id(ui, "conversation");
    /* Follow the answer while it arrives. The target is re-pinned every frame
     * because the scroll clamps to the height it measured last frame, and a
     * streamed answer can arrive for as long as the model needs. */
    if (app->asked_once) {
        muse_reply probe;
        bool have = muse_generate(ui, c->k, &probe);
        bool arriving = have && (probe.live_text ? probe.streaming : t < probe.total);
        /* The last thing an answer does is grow a card (sources, actions, or
         * the error), and that happens after the final token, so keep the
         * newest line in view for a moment past the end. */
        if (arriving) app->settle = now + 0.6;
        if (arriving || now < app->settle) cui_scroll_to(ui, "chat", 1e6f);
    }
    cui_scroll(ui, .id = "chat", .width = CUI_FILL, .height = CUI_FILL, .fade_edges = true) {
        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = app->narrow ? 12 : 24, .pad_y = app->narrow ? 16 : 24) {
            cui_column(ui, .width = CUI_FILL, .max_width = app->narrow ? 0.0f : 760.0f, .gap = 14) {
                cui_chat_message(ui, "Why do immediate mode toolkits feel so fast? Cite a few sources.", .mine = true);
                cui_push_id(ui, "first");
                answer_block(ui, c, t, false);
                cui_pop_id(ui);
                /* Every later turn, in order. The last one is the question
                 * being asked now, so it is drawn with its answer below. */
                muse_reply hist;
                int turns = muse_generate(ui, c->k, &hist) ? hist.turn_count : 0;
                for (int i = 0; i + 1 < turns; i++) {
                    cui_push_id_int(ui, 100 + i);
                    if (hist.turns[i].mine) {
                        cui_gap(ui, 12);
                        cui_chat_message(ui, hist.turns[i].text, .mine = true);
                    } else {
                        cui_markdown(ui, "history", hist.turns[i].text, .size = 15);
                    }
                    cui_pop_id(ui);
                }
                if (app->asked_once) {
                    cui_gap(ui, 12);
                    cui_chat_message(ui, app->asked, .mine = true);
                    cui_push_id(ui, "second");
                    answer_block(ui, c, t, true);
                    cui_pop_id(ui);
                }
            }
        }
    }
    cui_pop_id(ui);
}

static void conversation_apply(muse_ctx *c) { muse_add_draw(c, MUSE_SLOT_CHAT_BODY, 0, conversation_draw); }

static const muse_plugin p_conversation = {
    .id = "conversation", .inject = "ui chat generate",
    .description = "The message list, the reasoning block, the tool call card and the answer.",
    .apply = conversation_apply,
};

/* ------------------------------------------------------------------------ */
/* composer: the draft, the attachments, the send                           */
/* ------------------------------------------------------------------------ */

/* With a key configured the picker names the model that actually answers, so
 * it never offers something the app would not call. */
static const cui_model *muse_models_now(int *count) {
    static cui_model live;
    if (muse_llm_key()[0]) {
        live.name = g_llm.model;
        live.detail = "the model in the settings";
        live.badge = NULL;
        live.icon = CUI_ICON_ZAP;
        *count = 1;
        return &live;
    }
    *count = 3;
    return muse_models;
}

static void composer_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    double t = app->started >= 0 ? cui_time(ui) - app->started : 99;
    /* One source of truth for "an answer is arriving": the engine when a model
     * is connected, the scripted timeline when there is none. */
    bool busy = app->asked_once && (muse_llm_key()[0] ? g_engine.busy : t < 7.5);
    int model_count = 0;
    const cui_model *models = muse_models_now(&model_count);
    if (app->model >= model_count) app->model = 0;
    cui_push_id(ui, "composer");
    cui_column(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = app->narrow ? 12 : 24, .pad_bottom = app->narrow ? 12 : 20) {
        cui_column(ui, .width = CUI_FILL, .max_width = app->narrow ? 0.0f : 760.0f, .gap = 8) {
            int ev = cui_chat_composer(ui, "composer", app->draft, sizeof app->draft, .placeholder = "Ask a follow up", .busy = busy,
                                       .attachments = app->files, .attachment_count = app->file_count, .removed = &app->removed,
                                       .models = models, .model_count = model_count, .model = &app->model);
            if (ev & CUI_COMPOSER_SEND) muse_send(ui, c->k);
            if (ev & CUI_COMPOSER_STOP) {
                if (muse_llm_key()[0]) muse_llm_cancel();
                else app->started = cui_time(ui) - 99;
            }
            if ((ev & CUI_COMPOSER_REMOVE) && app->removed >= 0 && app->removed < app->file_count) {
                for (int k = app->removed; k < app->file_count - 1; k++) app->files[k] = app->files[k + 1];
                app->file_count--;
            }
            if (ev & CUI_COMPOSER_ATTACH) cui_toast(ui, "Drop files on the window to attach them");
            cui_text(ui, "Answers can be wrong. Each one links the sources it used.", .size = 12, .color = CUI_COLOR_TEXT_MUTED,
                     .align = CUI_TEXT_CENTER, .width = CUI_FILL);
        }
    }
    cui_pop_id(ui);
}

static void composer_apply(muse_ctx *c) { muse_add_draw(c, MUSE_SLOT_CHAT_FOOT, 0, composer_draw); }

static const muse_plugin p_composer = {
    .id = "composer", .inject = "ui chat send",
    .description = "The input box, the attachments and the send button.",
    .apply = composer_apply,
};

/* ------------------------------------------------------------------------ */
/* sources: the citations pane                                              */
/* ------------------------------------------------------------------------ */

/* The chip carries the pane's name, so the body starts with the content. */
static void sources_draw(cui_ctx *ui, muse_ctx *c) {
    muse_reply reply;
    if (!muse_generate(ui, c->k, &reply)) return;
    cui_push_id(ui, "sources");
    cui_column(ui, .width = CUI_FILL, .gap = 10) {
        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
            cui_text(ui, "Cited in this answer", .size = 12.5f, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
            char n[16];
            snprintf(n, sizeof n, "%d", reply.source_count);
            cui_text(ui, n, .size = 12.5f, .color = CUI_COLOR_TEXT_MUTED);
        }
        if (reply.source_count == 0)
            cui_text(ui, "The answer cited nothing yet. Links in its markdown land here as cards.",
                     .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
        for (int k = 0; k < reply.source_count; k++) {
            cui_push_id_int(ui, k);
            cui_card(ui, .pad = 10, .gap = 4, .width = CUI_FILL) {
                cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    cui_icon(ui, CUI_ICON_GLOBE, 13, CUI_COLOR_TEXT_MUTED);
                    cui_text(ui, reply.sources[k].title, .size = 13, .font = CUI_FONT_MEDIUM, .width = CUI_FILL, .nowrap = true);
                }
                cui_text(ui, reply.sources[k].url, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED,
                         .font = CUI_FONT_MONO, .nowrap = true);
            }
            cui_pop_id(ui);
        }
        cui_text(ui, "One card per markdown link in the answer.", .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED);
    }
    cui_pop_id(ui);
}

static void sources_apply(muse_ctx *c) {
    muse_add_tab(c, "sources", "Sources", CUI_ICON_GLOBE, "Every link the answer cited, one card each.", 0, sources_draw);
}

static const muse_plugin p_sources = {
    .id = "sources", .inject = "ui chat generate",
    .description = "The citations the answer used, as a pane of the right sidebar.",
    .prompt = "Cite the sources you used, one link per claim.",
    .apply = sources_apply,
};

/* ------------------------------------------------------------------------ */
/* plan: the agent plan as a pane                                           */
/* ------------------------------------------------------------------------ */

static void plan_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    float t = app->asked_once && app->started >= 0 ? (float)(cui_time(ui) - app->started) : 99;
    /* The steps follow whatever is actually happening: the scripted timeline,
     * or the state of a real answer, so the panel never claims work that the
     * provider did not do. */
    muse_reply reply;
    bool have = app->asked_once && muse_generate(ui, c->k, &reply);
    bool real = have && reply.live_text;
    /* A failed call stops at the first step, and says so. */
    bool failed = real && reply.failed;
    bool searched = !failed && (real ? reply.tool_count > 0 : t > 3.6f);
    bool read = !failed && (real ? reply.source_count > 0 || !reply.streaming : t > 4.2f);
    bool wrote = !failed && (real ? (reply.answer && reply.answer[0] != 0) : t > 3.6f);
    bool checked = !failed && (real ? !reply.streaming && !reply.failed : t > 7.5f);
    cui_push_id(ui, "plan");
    cui_column(ui, .width = CUI_FILL, .gap = 14) {
        cui_plan_step steps[] = {
            { "Search for sources", failed ? "did not answer" : searched ? "3 results" : NULL,
              failed ? CUI_TASK_FAILED : searched ? CUI_TASK_DONE : CUI_TASK_RUNNING },
            { "Read the sources", read ? "3 of 3" : "Reading", read ? CUI_TASK_DONE : searched ? CUI_TASK_RUNNING : CUI_TASK_PENDING },
            { "Write the answer", NULL, wrote ? (checked ? CUI_TASK_DONE : CUI_TASK_RUNNING) : CUI_TASK_PENDING },
            { "Check the citations", NULL, checked ? CUI_TASK_DONE : CUI_TASK_PENDING },
        };
        cui_agent_plan(ui, "plan", steps, 4, .title = "This turn");
        if (real && (reply.prompt_tokens || reply.completion_tokens)) {
            char tokens[64];
            snprintf(tokens, sizeof tokens, "%d in, %d out", reply.prompt_tokens, reply.completion_tokens);
            cui_text(ui, tokens, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED);
        } else {
            cui_text(ui, "Steps appear as the turn runs.", .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED);
        }
    }
    cui_pop_id(ui);
}

static void plan_apply(muse_ctx *c) {
    muse_add_tab(c, "plan", "Plan", CUI_ICON_LIST_CHECKS, "The steps this turn is taking, as they happen.", 10, plan_draw);
}

static const muse_plugin p_plan = {
    .id = "plan", .inject = "ui chat", .description = "The running plan, as a pane of the right sidebar.",
    .apply = plan_apply,
};

/* ------------------------------------------------------------------------ */
/* files: what the conversation has to read                                 */
/* ------------------------------------------------------------------------ */

static void files_draw(cui_ctx *ui, muse_ctx *c) {
    (void)c;
    cui_push_id(ui, "files");
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        cui_text(ui, "Attached to this chat", .size = 12.5f, .color = CUI_COLOR_TEXT_SECONDARY);
        static const char *names[] = { "quarterly-report.pdf", "metrics.csv", "notes.md" };
        static const char *sizes[] = { "2.4 MB", "86 KB", "4 KB" };
        for (int k = 0; k < 3; k++) {
            cui_push_id_int(ui, k);
            if (cui_list_item(ui, names[k], .icon = CUI_ICON_FILE_TEXT, .trailing = sizes[k]))
                cui_toast(ui, names[k], .description = "This demo has no file viewer.", .tone = CUI_TONE_NEUTRAL);
            cui_pop_id(ui);
        }
        cui_box(ui, .height = CUI_PX(2)) {}
        if (cui_button(ui, "Attach a file", .icon = CUI_ICON_PLUS, .variant = CUI_BUTTON_OUTLINE,
                       .size = CUI_SIZE_SM, .full_width = true))
            cui_toast(ui, "Attach a file", .description = "The composer's paperclip does this.", .tone = CUI_TONE_NEUTRAL);
    }
    cui_pop_id(ui);
}

static void files_apply(muse_ctx *c) {
    muse_add_tab(c, "files", "Files", CUI_ICON_FILE_TEXT, "What this conversation has attached or read.", 20, files_draw);
}

static const muse_plugin p_files = {
    .id = "files", .inject = "ui chat", .description = "The files of the conversation, as a pane of the right sidebar.",
    .apply = files_apply,
};

/* ------------------------------------------------------------------------ */
/* suggestions: the try-asking prompts, as a pane                           */
/* ------------------------------------------------------------------------ */

static void suggestions_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    cui_push_id(ui, "suggestions");
    static const cui_prompt_suggestion sugg[] = {
        { CUI_ICON_CHART_BAR, "Compare with last quarter", "Revenue, churn and costs" },
        { CUI_ICON_LIST_CHECKS, "Turn this into a checklist", NULL },
        { CUI_ICON_GLOBE, "Find the sources behind this", NULL },
    };
    int pick = cui_prompt_suggestions(ui, "sugg", sugg, 3, .columns = 1);
    if (pick >= 0) snprintf(app->draft, sizeof app->draft, "%s", sugg[pick].title);
    cui_pop_id(ui);
}

static void suggestions_apply(muse_ctx *c) {
    muse_add_tab(c, "ideas", "Ideas", CUI_ICON_CHART_BAR, "Openers to try on this conversation.", 30, suggestions_draw);
}

static const muse_plugin p_suggestions = {
    .id = "suggestions", .inject = "ui chat", .description = "The try-asking prompts, as a pane of the right sidebar.",
    .apply = suggestions_apply,
};

/* ------------------------------------------------------------------------ */
/* mock-llm: the responder, behind the generate hook                        */
/* ------------------------------------------------------------------------ */

typedef struct mock_llm_state {
    int sends;                     /* how many questions it has answered */
} mock_llm_state;

static void mock_llm_generate(cui_ctx *ui, muse_ctx *c, void *event) {
    (void)ui;
    (void)c;
    muse_reply *out = event;
    /* With a key configured the real provider answers, so this one steps aside.
     * That is the same seam a second provider would use. */
    if (muse_llm_key()[0]) return;
    out->answer = muse_answer_text;
    out->sources = muse_sources;
    out->source_count = 3;
    out->think_at = 2.6f;
    out->tool_at = 1.2f;
    out->tool_done_at = 3.6f;
    out->answer_at = 3.6f;
    out->cite_at = 6.5f;
    out->total = 7.5f;
}

static void mock_llm_send(cui_ctx *ui, muse_ctx *c, void *event) {
    (void)ui; (void)event;
    mock_llm_state *st = c->state;
    st->sends++;
}

static void mock_llm_apply(muse_ctx *c) {
    muse_add_hook(c, MUSE_HOOK_GENERATE, mock_llm_generate);
    muse_add_hook(c, MUSE_HOOK_SEND, mock_llm_send);
    muse_add_tool(c, "web_search", "Search the web and read the top results.", "");
    muse_add_tool(c, "read_file", "Read a file the user attached.", "");
}

static const muse_plugin p_mock_llm = {
    .id = "mock-llm", .inject = "events tools prompt", .provides = "responder",
    .description = "The scripted responder: fills the reply through the generate hook, and only when no API key is set.",
    .prompt = "Answer in two short paragraphs and cite the sources you used.",
    .state_size = (int)sizeof(mock_llm_state),
    .apply = mock_llm_apply,
};

/* ------------------------------------------------------------------------ */
/* llm: the real provider, over HTTP, answering through the same hook       */
/* ------------------------------------------------------------------------ */

static void llm_send(cui_ctx *ui, muse_ctx *c, void *event) {
    (void)event;
    if (!muse_llm_key()[0]) return;              /* offline: the scripted one answers */
    muse_llm_start(c->k, cui_time(ui));
}

static void llm_generate(cui_ctx *ui, muse_ctx *c, void *event) {
    (void)ui;
    (void)c;
    muse_reply *out = event;
    if (!muse_llm_key()[0]) return;
    muse_lock();
    muse_net_state state = g_engine.state;
    if (state == MUSE_NET_IDLE) { muse_unlock(); return; }
    snprintf(g_view_text, sizeof g_view_text, "%s", g_engine.text);
    snprintf(g_view_reason, sizeof g_view_reason, "%s", g_engine.reasoning);
    out->prompt_tokens = g_engine.prompt_tokens;
    out->completion_tokens = g_engine.completion_tokens;
    out->tool_count = g_engine.tool_count < MUSE_MAX_TOOL_EVENTS ? g_engine.tool_count : MUSE_MAX_TOOL_EVENTS;
    memcpy(g_view_tools, g_engine.tools, sizeof g_view_tools);
    out->tools = g_view_tools;
    snprintf(out->error_buf, sizeof out->error_buf, "%s", g_engine.error);
    out->streaming = g_engine.busy;
    out->stopped = state == MUSE_NET_STOPPED;
    out->failed = state == MUSE_NET_FAILED;
    out->turn_count = g_engine.turn_count;
    memcpy(out->turns, g_engine.turns, sizeof out->turns);
    muse_unlock();
    out->error = out->error_buf;
    out->answer = g_view_text;
    out->reasoning = g_view_reason;
    out->live_text = true;
    out->source_count = muse_collect_links(g_view_text, g_view_sources, 3);
    out->sources = g_view_sources;
    out->think_at = out->tool_at = out->tool_done_at = out->answer_at = out->cite_at = 0.0f;
    out->total = 0.0f;
}

static void llm_apply(muse_ctx *c) {
    muse_add_hook(c, MUSE_HOOK_SEND, llm_send);
    muse_add_hook(c, MUSE_HOOK_GENERATE, llm_generate);
    muse_add_tool(c, "calculator", "Evaluate an arithmetic expression and return the result.",
                  "{\"type\":\"object\",\"properties\":{\"expression\":{\"type\":\"string\","
                  "\"description\":\"for example (4210 / 10000) * 100\"}},\"required\":[\"expression\"]}");
    muse_add_tool(c, "clock", "The current local date and time on this machine.", "");
}

static const muse_plugin p_llm = {
    .id = "llm", .inject = "events tools prompt", .provides = "responder",
    .description = "The real model: streams a chat completion over HTTP and runs the tools it asks for.",
    .prompt = "You have two tools: calculator and clock. Use them instead of guessing.",
    .apply = llm_apply,
};

/* ------------------------------------------------------------------------ */
/* llm-config: where the model is, as a dialog, with a test that proves it   */
/* ------------------------------------------------------------------------ */

typedef struct llm_config_state {
    bool was_open;
    int tab;
    char test[300];
    bool test_ok;
} llm_config_state;

typedef struct muse_probe { volatile bool busy; bool ok; char result[300]; } muse_probe;

static muse_probe g_probe;

#ifdef _WIN32
static DWORD WINAPI muse_probe_worker(LPVOID param) {
    muse_job *job = param;
    char body[2048];
    muse_sb b = { body, 0, (int)sizeof body };
    muse_sb_puts(&b, "{\"model\":");
    muse_sb_json(&b, job->cfg.model);
    muse_sb_puts(&b, ",\"stream\":false,\"max_tokens\":24,\"messages\":[{\"role\":\"user\","
                     "\"content\":\"Reply with the single word: ok\"}]}");
    bool sent = muse_http(job, body, b.len);
    muse_lock();
    g_probe.ok = sent && g_engine.error[0] == 0;
    if (g_probe.ok) {
        int tokens = g_engine.completion_tokens;
        if (tokens > 0)
            snprintf(g_probe.result, sizeof g_probe.result, "Connected. %s answered with %d token%s.", job->cfg.model,
                     tokens, tokens == 1 ? "" : "s");
        else
            snprintf(g_probe.result, sizeof g_probe.result, "Connected. %s answered.", job->cfg.model);
    } else {
        snprintf(g_probe.result, sizeof g_probe.result, "%s",
                 g_engine.error[0] ? g_engine.error : "No answer. Check the URL and the key.");
    }
    /* the test must not leave its one word where the conversation would draw it */
    g_engine.text_len = 0;
    g_engine.text[0] = 0;
    g_engine.state = MUSE_NET_IDLE;
    muse_unlock();
    free(job);
    g_probe.busy = false;
    return 0;
}
#endif

static void muse_probe_start(void) {
    const char *key = muse_llm_key();
    g_probe.result[0] = 0;
    if (!key[0]) {
        snprintf(g_probe.result, sizeof g_probe.result, "No key yet: paste one, or set %s.",
                 g_llm.api_key_env[0] ? g_llm.api_key_env : "the variable");
        g_probe.ok = false;
        return;
    }
    if (g_engine.busy) {
        snprintf(g_probe.result, sizeof g_probe.result, "Wait for the answer that is streaming.");
        g_probe.ok = false;
        return;
    }
#ifdef _WIN32
    muse_job *job = (muse_job *)calloc(1, sizeof *job);
    if (!job) return;
    job->cfg = g_llm;
    snprintf(job->key, sizeof job->key, "%s", key);
    g_probe.busy = true;
    HANDLE th = CreateThread(NULL, 0, muse_probe_worker, job, 0, NULL);
    if (th) CloseHandle(th);
    else { g_probe.busy = false; free(job); }
#else
    snprintf(g_probe.result, sizeof g_probe.result, "The transport is Windows only.");
#endif
}

static void llm_config_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    llm_config_state *st = c->state;
    if (!st->was_open && app->settings_open) {
        st->test[0] = 0;
        g_probe.result[0] = 0;
    }
    if (app->settings_open) {
        /* The real path, so the dialog can say where the file actually is. */
        static char where[700];
        char dir[512];
        muse_muse_dir(dir, sizeof dir);
        snprintf(where, sizeof where,
                 "Where this chat sends its questions. Saved as llm.json in %s; the key never leaves this machine.", dir);
        cui_dialog(ui, "Model", &app->settings_open, .width = 640, .description = where) {
            static const char *const llm_tabs[] = { "Connection", "Generation" };
            cui_tabs(ui, "llm-tabs", llm_tabs, 2, &st->tab);
            if (st->tab == 0) {
                cui_input(ui, "base", g_llm.base_url, sizeof g_llm.base_url, .label = "Base URL",
                          .icon = CUI_ICON_SERVER, .hint = "An OpenAI compatible endpoint, for example https://maas.hikvision.com.cn/v1");
                cui_input(ui, "model", g_llm.model, sizeof g_llm.model, .label = "Model", .icon = CUI_ICON_SPARKLES,
                          .hint = "The model id, exactly as the provider spells it.");
                cui_row(ui, .gap = 6) {
                    if (cui_button(ui, "DeepSeek-V4-Flash-0731", .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM))
                        snprintf(g_llm.model, sizeof g_llm.model, "%s", "DeepSeek-V4-Flash-0731");
                    if (cui_button(ui, "Qwen3.8-27B", .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM))
                        snprintf(g_llm.model, sizeof g_llm.model, "%s", "Qwen3.8-27B");
                }
                cui_input(ui, "key", g_llm.api_key, sizeof g_llm.api_key, .label = "API key", .password = true,
                          .icon = CUI_ICON_KEY_ROUND,
                          .hint = "Stored in clear text in your user profile, so this file is not one to share.");
                cui_input(ui, "env", g_llm.api_key_env, sizeof g_llm.api_key_env, .label = "Or read the key from",
                          .hint = "A variable name. Used when the field above is empty.");
                cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    bool have = muse_llm_key()[0] != 0;
                    cui_badge(ui, have ? "key set" : "no key", .tone = have ? CUI_TONE_SUCCESS : CUI_TONE_WARNING,
                              .size = CUI_SIZE_SM, .dot = true);
                    cui_text(ui, have ? "This window will call the model above." : "Without a key the scripted responder answers instead.",
                             .size = 12.5f, .color = CUI_COLOR_TEXT_MUTED, .width = CUI_FILL);
                }
            } else {
                cui_textarea(ui, "sys", g_llm.extra_system, sizeof g_llm.extra_system, .label = "System prompt",
                             .hint = "What the plugins declared is sent first, then this.", .height = 84);
                cui_slider(ui, "Temperature", &g_llm.temperature, 0, 2, .step = 0.05f, .show_value = true, .format = "%.2f");
                double tokens = g_llm.max_tokens;
                if (cui_number(ui, "tokens", &tokens, 64, 32768, .label = "Max tokens", .step = 64)) g_llm.max_tokens = (int)tokens;
                double window = g_llm.context_window;
                if (cui_number(ui, "window", &window, 8000, 1000000, .label = "Context window", .step = 1000))
                    g_llm.context_window = (int)window;
                cui_switch(ui, "Stream the answer", &g_llm.stream,
                           .description = "Token by token as the model writes, instead of one block at the end.");
            }
            cui_dialog_footer(ui) {
                if (g_probe.busy) cui_text(ui, "Testing...", .size = 12.5f, .color = CUI_COLOR_TEXT_MUTED);
                else if (g_probe.result[0]) {
                    cui_icon(ui, g_probe.ok ? CUI_ICON_CIRCLE_CHECK : CUI_ICON_TRIANGLE_ALERT, 14,
                             g_probe.ok ? CUI_COLOR_SUCCESS : CUI_COLOR_WARNING);
                    cui_text(ui, g_probe.result, .size = 12.5f, .width = CUI_FILL,
                             .color = g_probe.ok ? CUI_COLOR_TEXT_SECONDARY : CUI_COLOR_WARNING);
                }
                cui_spacer(ui);
                if (cui_button(ui, "Test", .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM,
                               .disabled = g_probe.busy))
                    muse_probe_start();
                if (cui_button(ui, "Done", .size = CUI_SIZE_SM)) {
                    app->settings_open = false;
                    muse_llm_config_save();
                }
            }
        }
    }
    if (st->was_open && !app->settings_open) muse_llm_config_save();
    st->was_open = app->settings_open;
}

static void llm_config_apply(muse_ctx *c) { muse_add_draw(c, MUSE_SLOT_OVERLAY, 10, llm_config_draw); }

static const muse_plugin p_llm_config = {
    .id = "llm-config", .inject = "ui registry", .provides = "config",
    .description = "The model settings: base URL, key, model, temperature, and a test that proves them.",
    .state_size = (int)sizeof(llm_config_state),
    .apply = llm_config_apply,
};

/* ------------------------------------------------------------------------ */
/* devtools: the plugin manager, which is itself a plugin                  */
/* ------------------------------------------------------------------------ */

typedef struct devtools_state {
    int tab;
} devtools_state;

static void devtools_plugins_page(cui_ctx *ui, muse_ctx *c) {
    muse_kernel *k = c->k;
    for (int i = 0; i < k->instance_count; i++) {
        muse_instance *in = &k->instances[i];
        cui_push_id(ui, in->plugin->id);
        cui_row(ui, .width = CUI_FILL, .gap = 12, .pad_y = 6, .align = CUI_ALIGN_CENTER) {
            cui_column(ui, .width = CUI_FILL, .gap = 2) {
                cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    cui_text(ui, in->plugin->id, .font = CUI_FONT_MONO, .size = 13, .nowrap = true);
                    if (in->pending) cui_badge(ui, "waiting", .tone = CUI_TONE_WARNING, .size = CUI_SIZE_SM);
                    else if (!in->enabled) cui_badge(ui, "off", .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                    else cui_badge(ui, "live", .tone = CUI_TONE_SUCCESS, .size = CUI_SIZE_SM);
                    if (in->from_patch && !in->enabled) cui_badge(ui, "patch", .tone = CUI_TONE_INFO, .size = CUI_SIZE_SM);
                    if (in->plugin->pinned) cui_badge(ui, "base", .tone = CUI_TONE_INFO, .size = CUI_SIZE_SM);
                }
                cui_text(ui, in->plugin->description, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
                if (in->plugin->inject[0]) {
                    char line[128];
                    snprintf(line, sizeof line, "inject: %s", in->plugin->inject);
                    cui_text(ui, line, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED, .font = CUI_FONT_MONO, .nowrap = true);
                }
            }
            /* The manager cannot switch itself off: it is in the base bundle,
             * and nothing would be left to switch it back on with. */
            bool on = in->enabled;
            if (in->plugin->pinned) cui_switch(ui, "", &on, .disabled = true);
            else if (cui_switch(ui, "", &on) && on != in->enabled) {
                in->enabled = on;
                k->dirty = true;
            }
        }
        cui_pop_id(ui);
    }
}

static void devtools_prompt_page(cui_ctx *ui, muse_ctx *c) {
    muse_kernel *k = c->k;
    if (k->prompt_count == 0) cui_text(ui, "No plugin contributes a prompt section.", .size = 13, .color = CUI_COLOR_TEXT_MUTED);
    for (int i = 0; i < k->prompt_count; i++) {
        cui_column(ui, .width = CUI_FILL, .gap = 2, .pad = 10, .radius = 10, .bg = CUI_COLOR_SURFACE_MUTED) {
            cui_text(ui, k->prompts[i].owner->id, .font = CUI_FONT_MONO, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
            cui_text(ui, k->prompts[i].text, .size = 12.5f);
        }
    }
}

static void devtools_tools_page(cui_ctx *ui, muse_ctx *c) {
    muse_kernel *k = c->k;
    if (k->tool_count == 0) cui_text(ui, "No plugin registers a tool.", .size = 13, .color = CUI_COLOR_TEXT_MUTED);
    for (int i = 0; i < k->tool_count; i++) {
        cui_push_id_int(ui, i);
        cui_row(ui, .width = CUI_FILL, .gap = 10, .pad_y = 6, .align = CUI_ALIGN_CENTER) {
            cui_icon(ui, CUI_ICON_TERMINAL, 14, CUI_COLOR_TEXT_SECONDARY);
            cui_column(ui, .width = CUI_FILL, .gap = 1) {
                cui_text(ui, k->tools[i].name, .font = CUI_FONT_MONO, .size = 13, .nowrap = true);
                cui_text(ui, k->tools[i].description, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
            }
            cui_badge(ui, k->tools[i].owner->id, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
        }
        cui_pop_id(ui);
    }
}

static void devtools_draw(cui_ctx *ui, muse_ctx *c) {
    muse_app *app = c->k->app;
    if (!app->plugins_open) return;
    devtools_state *st = c->state;
    static const char *const tabs[] = { "Plugins", "System prompt", "Tools" };
    cui_push_id(ui, "devtools");
    cui_dialog(ui, "Composition", &app->plugins_open, .width = 620) {
        cui_text(ui, "Every piece of this window is a plugin. Turning one off removes it from the composition on the next frame.",
                 .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
        cui_tabs(ui, "dtabs", tabs, 3, &st->tab);
        cui_scroll(ui, .id = "dt-body", .width = CUI_FILL, .height = CUI_PX(440), .fade_edges = true) {
            if (st->tab == 0) devtools_plugins_page(ui, c);
            else if (st->tab == 1) devtools_prompt_page(ui, c);
            else devtools_tools_page(ui, c);
        }
        cui_dialog_footer(ui) {
            if (cui_button(ui, "Close", .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM)) app->plugins_open = false;
        }
    }
    cui_pop_id(ui);
}

static void devtools_apply(muse_ctx *c) { muse_add_draw(c, MUSE_SLOT_OVERLAY, 0, devtools_draw); }

static const muse_plugin p_devtools = {
    .id = "devtools", .inject = "ui registry", .description = "The plugin manager: what is in the composition, and switches for it.",
    .pinned = true,
    .state_size = (int)sizeof(devtools_state),
    .apply = devtools_apply,
};

/* ------------------------------------------------------------------------ */
/* shell: the frame, and the only plugin that knows where regions are       */
/* ------------------------------------------------------------------------ */

static void shell_draw(cui_ctx *ui, muse_ctx *c) {
    muse_kernel *k = c->k;
    muse_app *app = k->app;
    float vw = cui_viewport_size(ui).x;
    /* The column is a column of the page, not a card over it: below 1180 it has
     * no room, so it takes the fullscreen presentation instead. */
    bool wanted = app->aside_open && muse_slot_any(k, MUSE_SLOT_ASIDE);
    bool docked = vw >= 1180 && wanted && !app->aside_full;
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH, .bg = CUI_COLOR_BACKGROUND) {
        if (!app->narrow) {
            float left = app->rail ? 56.0f : 268.0f;
            cui_column(ui, .width = CUI_PX(left), .height = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED,
                       .pad = app->rail ? 8 : 10) {
                muse_draw_slot(ui, k, MUSE_SLOT_SIDEBAR);
            }
            cui_separator(ui);
        }
        if (docked) {
            /* A draggable divider, so the column is as wide as the reader wants. */
            cui_split(ui, "shell", &app->aside_ratio, .min_first = 520, .min_second = 280,
                      .width = CUI_FILL, .height = CUI_FILL) {
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                    muse_draw_slot(ui, k, MUSE_SLOT_TOPBAR);
                    muse_draw_slot(ui, k, MUSE_SLOT_CHAT_HEAD);
                    cui_separator(ui);
                    muse_draw_slot(ui, k, MUSE_SLOT_CHAT_BODY);
                    muse_draw_slot(ui, k, MUSE_SLOT_CHAT_FOOT);
                }
                cui_split_next(ui);
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
                    muse_draw_slot(ui, k, MUSE_SLOT_ASIDE);
                }
            }
        } else if (wanted) {
            /* The fullscreen presentation: the panel takes the conversation's
             * place and the whole window, strip first. Below 1180 it is the only
             * presentation there is room for. */
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
                muse_draw_slot(ui, k, MUSE_SLOT_ASIDE);
            }
        } else {
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                muse_draw_slot(ui, k, MUSE_SLOT_TOPBAR);
                muse_draw_slot(ui, k, MUSE_SLOT_CHAT_HEAD);
                cui_separator(ui);
                muse_draw_slot(ui, k, MUSE_SLOT_CHAT_BODY);
                muse_draw_slot(ui, k, MUSE_SLOT_CHAT_FOOT);
            }
        }
    }
    muse_draw_slot(ui, k, MUSE_SLOT_OVERLAY);
    if (app->narrow) {
        cui_sheet(ui, "Muse", &app->drawer, .side = CUI_SIDE_LEFT, .size = 300) {
            muse_draw_slot(ui, k, MUSE_SLOT_SIDEBAR);
        }
    }
}

static void shell_apply(muse_ctx *c) {
    muse_add_draw(c, MUSE_SLOT_ROOT, 0, shell_draw);
}

static const muse_plugin p_shell = {
    .id = "shell", .inject = "ui chat", .provides = "layout",
    .description = "The frame: three columns, and the slots the other plugins draw into.",
    .prompt = "You are Muse, a chat assistant in a window built out of plugins.",
    .apply = shell_apply,
};

/* ------------------------------------------------------------------------ */
/* The composition: bundles, then cordis.patch.yml, then the frame          */
/* ------------------------------------------------------------------------ */

/* insert order is apply order; the shell goes first so it owns the frame. */
static const muse_plugin *const muse_bundle[] = {
    &p_shell, &p_topbar, &p_sidebar, &p_rightbar, &p_models, &p_conversation, &p_composer,
    &p_sources, &p_plan, &p_files, &p_suggestions, &p_llm, &p_llm_config, &p_mock_llm, &p_devtools,
};
enum { MUSE_BUNDLE_COUNT = (int)(sizeof muse_bundle / sizeof *muse_bundle) };

/* cordis.patch.yml, in C. A line per plugin to turn off by default; the
 * plugin manager switches it back on at runtime. -1 leaves a plugin alone. */
typedef struct muse_patch {
    const char *id;
    int disabled;
} muse_patch;

static const muse_patch muse_patches[] = {
    { "suggestions", 1 },          /* off by default: this is the patch doing its job */
};
enum { MUSE_PATCH_COUNT = (int)(sizeof muse_patches / sizeof *muse_patches) };

/* ---- kernel internals ---- */

static muse_instance *muse_find(muse_kernel *k, const char *id) {
    for (int i = 0; i < k->instance_count; i++)
        if (strcmp(k->instances[i].plugin->id, id) == 0) return &k->instances[i];
    return NULL;
}

static bool muse_service_present(muse_kernel *k, const char *name) {
    static const char *const builtin[] = { "ui", "chat", "tools", "prompt", "events", "layout", "registry", "send", "generate" };
    for (int i = 0; i < (int)(sizeof builtin / sizeof *builtin); i++)
        if (strcmp(builtin[i], name) == 0) return true;
    for (int i = 0; i < k->instance_count; i++) {
        if (!k->instances[i].enabled) continue;
        const char *served = k->instances[i].plugin->provides;
        if (!served || !served[0]) continue;
        char buf[128];
        snprintf(buf, sizeof buf, "%s", served);
        for (char *tok = strtok(buf, " "); tok; tok = strtok(NULL, " "))
            if (strcmp(tok, name) == 0) return true;
    }
    return false;
}

static void muse_add_draw(muse_ctx *c, muse_slot slot, int order, muse_draw_fn fn) {
    muse_kernel *k = c->k;
    if (k->draw_count >= MUSE_MAX_DRAWS) return;
    k->draws[k->draw_count++] = (muse_draw){ slot, order, fn, c->plugin };
}

static void muse_add_hook(muse_ctx *c, muse_hook hook, muse_hook_fn fn) {
    muse_kernel *k = c->k;
    if (k->hook_count >= MUSE_MAX_HOOKS) return;
    k->hooks[k->hook_count++] = (muse_hook_entry){ hook, fn, c->plugin };
}

static void muse_add_tool(muse_ctx *c, const char *name, const char *description, const char *params) {
    muse_kernel *k = c->k;
    if (k->tool_count >= MUSE_MAX_TOOLS) return;
    k->tools[k->tool_count++] = (muse_tool){ name, description, params, c->plugin };
}

/* A pane type for the right sidebar. Whether one is showing belongs to the
 * window, not to the plugin, so a rebuild cannot reopen a closed pane. */
static void muse_add_tab(muse_ctx *c, const char *id, const char *title, const char *icon, const char *detail,
                         int order, muse_draw_fn draw) {
    muse_kernel *k = c->k;
    if (k->tab_count >= MUSE_MAX_TABS) return;
    k->tabs[k->tab_count++] = (muse_right_tab){ id, title, icon, detail, order, draw, c->plugin };
}

/* Rebuild the composition when something changed: every plugin that is on
 * and has its services applies again, in bundle order. */
static void muse_sync(muse_kernel *k, muse_app *app) {
    k->app = app;
    if (k->instance_count == 0) {
        for (int i = 0; i < MUSE_BUNDLE_COUNT; i++) {
            k->instances[i].plugin = muse_bundle[i];
            k->instances[i].enabled = true;
            k->instances[i].from_patch = false;
            k->instances[i].state = k->state_pool[i];
            k->instance_count++;
        }
        for (int i = 0; i < MUSE_PATCH_COUNT; i++) {
            muse_instance *in = muse_find(k, muse_patches[i].id);
            if (!in || muse_patches[i].disabled < 0) continue;
            in->enabled = !muse_patches[i].disabled;
            in->from_patch = true;
        }
        k->dirty = true;
    }
    if (!k->dirty) return;
    k->dirty = false;
    k->draw_count = k->hook_count = k->tool_count = k->prompt_count = 0;
    for (int i = 0; i < k->instance_count; i++) {
        muse_instance *in = &k->instances[i];
        in->pending = false;
        if (!in->enabled) continue;
        /* inject: a plugin waits while a service it needs is missing */
        bool ready = true;
        if (in->plugin->inject && in->plugin->inject[0]) {
            char buf[128];
            snprintf(buf, sizeof buf, "%s", in->plugin->inject);
            for (char *tok = strtok(buf, " "); tok; tok = strtok(NULL, " ")) {
                if (!muse_service_present(k, tok)) { ready = false; break; }
            }
        }
        if (!ready) {
            in->pending = true;
            continue;
        }
        memset(in->state, 0, MUSE_STATE_CAP);
        muse_ctx c = { k, in->plugin, in->state };
        if (in->plugin->apply) in->plugin->apply(&c);
        /* a declared prompt section is a contribution, not an imperative call */
        if (in->plugin->prompt && k->prompt_count < MUSE_MAX_PROMPTS)
            k->prompts[k->prompt_count++] = (muse_prompt){ in->plugin->prompt, in->plugin };
    }
    /* draws within a slot go in ascending order: sources, plan, suggestions */
    for (int i = 1; i < k->draw_count; i++) {
        muse_draw cur = k->draws[i];
        int j = i - 1;
        while (j >= 0 && (k->draws[j].slot > cur.slot || (k->draws[j].slot == cur.slot && k->draws[j].order > cur.order))) {
            k->draws[j + 1] = k->draws[j];
            j--;
        }
        k->draws[j + 1] = cur;
    }
}

static void muse_draw_slot(cui_ctx *ui, muse_kernel *k, muse_slot slot) {
    for (int i = 0; i < k->draw_count; i++) {
        if (k->draws[i].slot != slot) continue;
        const muse_plugin *p = k->draws[i].owner;
        muse_instance *in = muse_find(k, p->id);
        muse_ctx c = { k, p, in ? in->state : NULL };
        k->draws[i].fn(ui, &c);
    }
}

/* Whether anything draws into a region. The shell asks before it gives a region
 * any room: with the plugin that owns the right column turned off, the column is
 * not drawn at all and the conversation takes the window back. */
static bool muse_slot_any(const muse_kernel *k, muse_slot slot) {
    for (int i = 0; i < k->draw_count; i++)
        if (k->draws[i].slot == slot) return true;
    return false;
}

/* The chat service: pre_send may rewrite the draft, then the question is
 * appended and send hooks hear about it. */
static bool muse_send(cui_ctx *ui, muse_kernel *k) {
    muse_app *app = k->app;
    muse_send_event ev = { app->draft, (int)sizeof app->draft, true };
    for (int i = 0; i < k->hook_count; i++) {
        if (k->hooks[i].hook != MUSE_HOOK_PRE_SEND) continue;
        muse_instance *in = muse_find(k, k->hooks[i].owner->id);
        muse_ctx c = { k, k->hooks[i].owner, in ? in->state : NULL };
        k->hooks[i].fn(ui, &c, &ev);
        if (!ev.accepted) return false;
    }
    if (app->draft[0] == 0) return false;
    snprintf(app->asked, sizeof app->asked, "%s", app->draft);
    app->draft[0] = 0;
    app->asked_once = true;
    app->started = cui_time(ui);
    for (int i = 0; i < k->hook_count; i++) {
        if (k->hooks[i].hook != MUSE_HOOK_SEND) continue;
        muse_instance *in = muse_find(k, k->hooks[i].owner->id);
        muse_ctx c = { k, k->hooks[i].owner, in ? in->state : NULL };
        k->hooks[i].fn(ui, &c, &ev);
    }
    return true;
}

/* The model seam: the first generate hook to answer wins. No hook, no
 * answer, and the conversation says so. */
static bool muse_generate(cui_ctx *ui, muse_kernel *k, muse_reply *out) {
    memset(out, 0, sizeof *out);
    for (int i = 0; i < k->hook_count; i++) {
        if (k->hooks[i].hook != MUSE_HOOK_GENERATE) continue;
        muse_instance *in = muse_find(k, k->hooks[i].owner->id);
        muse_ctx c = { k, k->hooks[i].owner, in ? in->state : NULL };
        k->hooks[i].fn(ui, &c, out);
        if (out->answer) return true;
    }
    return false;
}

/* The app state and the kernel sit at file scope so the offscreen harness can
 * drive them without a window: start an answer, turn a plugin off, come back. */
static muse_kernel g_kernel;

static muse_app g_muse = {
    .started = -1,
    .files = { "quarterly-report.pdf", "metrics.csv" },
    .file_count = 2,
    .removed = -1,
    .draft = "Now compare these numbers with last quarter.",
    .aside_open = true,
    .aside_ratio = 0.72f,
};

static void muse_frame(cui_ctx *ui, void *user) {
    muse_app *app = user;
    float vw = cui_viewport_size(ui).x;
    app->narrow = vw < 760;
    if (!app->narrow) app->drawer = false;
    /* A window with room for both sidebars opens with both; a narrow one opens
     * on the conversation, and the panel is one click away in its corner. */
    if (!app->aside_seeded) {
        app->aside_open = vw >= 1180.0f;
        app->aside_seeded = true;
    }
    muse_sync(&g_kernel, app);
    muse_draw_slot(ui, &g_kernel, MUSE_SLOT_ROOT);
}

/* The lock must exist before any plugin is applied or any thread touches the
 * engine, so this is the first thing that happens. The offscreen harness calls
 * it too, which is why it is its own function. */
static void muse_init(void) {
#ifdef _WIN32
    InitializeCriticalSection(&g_engine.lock);
    g_engine.lock_ready = true;
#endif
    muse_llm_config_load();
}

int main(void) {
    muse_init();
    return cui_app_run(&(cui_app_desc){ .title = "Muse (plugins)", .width = 1440, .height = 900,
                                        .theme = CUI_THEME_DARK, .accent = CUI_ACCENT_NEUTRAL }, muse_frame, &g_muse);
}
