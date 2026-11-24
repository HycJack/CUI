/* The kernel: services, slots, hooks, lifecycle.
 *
 * Everything the rest of the program knows about the plugin system is in this
 * one header: the module shape, the regions, the request waterfall, and the
 * four calls a plugin may make from apply. The kernel itself owns the frame,
 * the service graph and the waterfall; it knows no plugin by name. */
#ifndef LOOM_KERNEL_H
#define LOOM_KERNEL_H

#include "core/chat.h"

#include <cui/cui.h>

/* ------------------------------------------------------------------------ */
/* The kernel: services, slots, hooks, lifecycle                            */
/* ------------------------------------------------------------------------ */

#define LOOM_MAX_PLUGINS 16
#define LOOM_MAX_DRAWS   32
#define LOOM_MAX_HOOKS    8
#define LOOM_MAX_TOOLS    8
#define LOOM_MAX_PROMPTS  8
#define LOOM_STATE_CAP  2048

/* A plugin's state has to fit the pool the kernel hands out. The kernel zeroes
 * exactly the bytes a descriptor declares, so the number has to be true; this
 * proves it at build time, in the file that knows the struct. A negative array
 * length is how C99 says "this cannot be", and the typedef name carries the
 * plugin's own type, so two plugins cannot collide in the amalgamation. */
#define LOOM_STATE_FITS(type) \
    typedef char loom_state_fits_##type[(sizeof(type) <= LOOM_STATE_CAP) ? 1 : -1]

/* The regions the shell draws. A plugin names the one it adds into. */
typedef enum loom_slot {
    LOOM_SLOT_ROOT = 0,
    LOOM_SLOT_TOPBAR,
    LOOM_SLOT_SIDEBAR,
    LOOM_SLOT_CHAT_HEAD,
    LOOM_SLOT_CHAT_TOOLS,          /* the end of the conversation header's row */
    LOOM_SLOT_CHAT_BODY,
    LOOM_SLOT_CHAT_FOOT,
    LOOM_SLOT_ASIDE,
    LOOM_SLOT_OVERLAY,
    LOOM_SLOT_COUNT
} loom_slot;

/* The request waterfall. Each hook decides what happens next, in order. */
typedef enum loom_hook {
    LOOM_HOOK_PRE_SEND = 0,        /* may rewrite or refuse the draft */
    LOOM_HOOK_SEND,                /* the question was appended */
    LOOM_HOOK_GENERATE,            /* fill the reply: the model seam */
    LOOM_HOOK_AFTER,               /* the answer is on screen */
    LOOM_HOOK_COUNT
} loom_hook;

typedef struct loom_kernel loom_kernel;
typedef struct loom_ctx loom_ctx;

typedef void (*loom_draw_fn)(cui_ctx *ui, loom_ctx *ctx);
typedef void (*loom_hook_fn)(cui_ctx *ui, loom_ctx *ctx, void *event);

/* The module shape: what a plugin file exports. */
typedef struct loom_plugin {
    const char *id;                /* the name patches and the dialog use */
    const char *inject;            /* services it needs, space separated */
    const char *provides;          /* services it adds, space separated */
    const char *description;       /* one line, shown in the plugin manager */
    const char *prompt;            /* a system prompt section, if it has one */
    int state_size;                /* bytes of state the kernel keeps for it */
    bool pinned;                   /* in the base bundle: the manager cannot turn it off */
    void (*apply)(loom_ctx *ctx);  /* register into slots, hooks and tools */
    void (*dispose)(loom_ctx *ctx);
} loom_plugin;

/* What apply receives. One per plugin, made fresh when the tree is applied. */
struct loom_ctx {
    loom_kernel *k;
    const loom_plugin *plugin;
    void *state;
};

typedef struct loom_draw {
    loom_slot slot;
    int order;                     /* lower draws first within a slot */
    loom_draw_fn fn;
    const loom_plugin *owner;
} loom_draw;

typedef struct loom_hook_entry {
    loom_hook hook;
    loom_hook_fn fn;
    const loom_plugin *owner;
} loom_hook_entry;

typedef struct loom_tool {
    const char *name;
    const char *description;
    const char *params;            /* the JSON schema the model is given, "" for none */
    const loom_plugin *owner;
} loom_tool;

typedef struct loom_prompt {
    const char *text;
    const loom_plugin *owner;
} loom_prompt;

/* A pane type of the right sidebar, as Cordis registers a tab type: the
 * declaration names it, another plugin draws its body into the dock. */
typedef struct loom_right_tab {
    const char *id;                /* stable identity: a title can be retitled */
    const char *title;             /* the chip, and the guide card's name */
    const char *icon;
    const char *detail;            /* the line under the guide card's title */
    int order;                     /* lower sorts first in the strip */
    loom_draw_fn draw;
    const loom_plugin *owner;
} loom_right_tab;

typedef struct loom_instance {
    const loom_plugin *plugin;
    bool enabled;
    bool pending;                  /* an injected service is missing */
    bool from_patch;               /* its default came from the patch table */
    bool applied;                  /* its apply ran and its dispose has not */
    void *state;
} loom_instance;

/* cordis.patch.yml, in C: a line per plugin whose default is off. The
 * composition root passes it in, so the kernel never learns a plugin name. */
typedef struct loom_patch {
    const char *id;
    int disabled;                  /* 1: off by default, -1: leave it alone */
} loom_patch;

struct loom_kernel {
    loom_app *app;
    const loom_plugin *const *bundle;   /* insert order is apply order */
    int bundle_count;
    const loom_patch *patches;
    int patch_count;
    loom_instance instances[LOOM_MAX_PLUGINS];
    int instance_count;
    loom_draw draws[LOOM_MAX_DRAWS];
    int draw_count;
    loom_hook_entry hooks[LOOM_MAX_HOOKS];
    int hook_count;
    loom_tool tools[LOOM_MAX_TOOLS];
    int tool_count;
    loom_prompt prompts[LOOM_MAX_PROMPTS];
    int prompt_count;
    loom_right_tab tabs[LOOM_MAX_TABS];
    int tab_count;
    bool dirty;                    /* rebuild the composition next frame */
    unsigned char state_pool[LOOM_MAX_PLUGINS][LOOM_STATE_CAP];
};

/* What a plugin may do from apply. The prompt section is declared in the
 * descriptor, not registered, as Cordis does with systemPrompt.section, and
 * apply and dispose are the pair Cordis reloads a plugin with: every rebuild
 * disposes what it applied, then applies it again. */
void loom_add_draw(loom_ctx *c, loom_slot slot, int order, loom_draw_fn fn);
void loom_add_hook(loom_ctx *c, loom_hook hook, loom_hook_fn fn);
/* A tool is a promise the worker can run it: the request carries every tool
 * registered here, and `loom_run_tool` is what answers for the name. Register
 * one only where something can serve it. */
void loom_add_tool(loom_ctx *c, const char *name, const char *description, const char *params);
void loom_add_tab(loom_ctx *c, const char *id, const char *title, const char *icon, const char *detail,
                         int order, loom_draw_fn draw);

/* What a plugin may do from a slot or a hook. */
void loom_draw_slot(cui_ctx *ui, loom_kernel *k, loom_slot slot);   /* draw a region's plugins */
bool loom_slot_any(const loom_kernel *k, loom_slot slot);          /* does any plugin draw there */
bool loom_send(cui_ctx *ui, loom_kernel *k);                    /* the composer's send */
bool loom_generate(cui_ctx *ui, loom_kernel *k, loom_reply *out);

/* The event a pre_send or send hook receives. */
typedef struct loom_send_event {
    char *draft;
    int cap;
    bool accepted;
} loom_send_event;

/* Hand the kernel the bundle and the patches. Called once, before the first
 * frame; after that the tree is the kernel's business. */
void loom_kernel_configure(loom_kernel *k, const loom_plugin *const *bundle, int count,
                           const loom_patch *patches, int patch_count);

/* Rebuild the composition if something changed, then draw the frame. */
void loom_sync(loom_kernel *k, loom_app *app);

#endif /* LOOM_KERNEL_H */
