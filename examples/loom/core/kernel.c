/* The kernel, implemented: the service graph, the waterfall, and the draw of
 * one region. What a plugin sees of all this is the four calls in kernel.h. */

#include "core/kernel.h"

#include <stdio.h>
#include <string.h>

static loom_instance *loom_find(loom_kernel *k, const char *id) {
    for (int i = 0; i < k->instance_count; i++)
        if (strcmp(k->instances[i].plugin->id, id) == 0) return &k->instances[i];
    return NULL;
}

/* ---- space separated words ----
 *
 * The service graph walks two lists at once: a plugin's inject list, and inside
 * that walk every plugin's provides list. strtok keeps one save pointer for the
 * whole program, so the inner walk would leave the outer one pointing into the
 * wrong string and quietly drop the rest of an inject list. The scanner below
 * carries its own cursor instead, and compares words without copying them. */

static const char *loom_next_word(const char **p, int *len) {
    const char *s = *p;
    while (*s == ' ') s++;
    if (!*s) {
        *p = s;
        return NULL;
    }
    const char *start = s;
    while (*s && *s != ' ') s++;
    *len = (int)(s - start);
    *p = s;
    return start;
}

static bool loom_word_eq(const char *a, int alen, const char *b, int blen) {
    return a && b && alen == blen && memcmp(a, b, (size_t)alen) == 0;
}

/* The services the kernel itself offers, the way a Cordis host's own services
 * are always there: the frame's context and the chat state, the tool, prompt
 * and tab registries, and the two calls that drive a request. Everything else
 * comes from a plugin's `provides`, which is why `layout` is not in this list. */
static const char *const loom_core_services[] = { "ui",     "chat", "tools",    "prompt",
                                                  "events", "registry", "send", "generate" };

static bool loom_service_present(loom_kernel *k, const char *name, int len) {
    for (int i = 0; i < (int)(sizeof loom_core_services / sizeof *loom_core_services); i++)
        if (loom_word_eq(name, len, loom_core_services[i], (int)strlen(loom_core_services[i]))) return true;
    for (int i = 0; i < k->instance_count; i++) {
        if (!k->instances[i].enabled) continue;
        const char *served = k->instances[i].plugin->provides;
        if (!served || !served[0]) continue;
        const char *p = served;
        int wlen = 0;
        const char *word;
        while ((word = loom_next_word(&p, &wlen)))
            if (loom_word_eq(name, len, word, wlen)) return true;
    }
    return false;
}

void loom_add_draw(loom_ctx *c, loom_slot slot, int order, loom_draw_fn fn) {
    loom_kernel *k = c->k;
    if (k->draw_count >= LOOM_MAX_DRAWS) return;
    k->draws[k->draw_count++] = (loom_draw){ slot, order, fn, c->plugin };
}

void loom_add_hook(loom_ctx *c, loom_hook hook, loom_hook_fn fn) {
    loom_kernel *k = c->k;
    if (k->hook_count >= LOOM_MAX_HOOKS) return;
    k->hooks[k->hook_count++] = (loom_hook_entry){ hook, fn, c->plugin };
}

void loom_add_tool(loom_ctx *c, const char *name, const char *description, const char *params) {
    loom_kernel *k = c->k;
    if (k->tool_count >= LOOM_MAX_TOOLS) return;
    k->tools[k->tool_count++] = (loom_tool){ name, description, params, c->plugin };
}

/* A pane type for the right sidebar. Whether one is showing belongs to the
 * window, not to the plugin, so a rebuild cannot reopen a closed pane. */
void loom_add_tab(loom_ctx *c, const char *id, const char *title, const char *icon, const char *detail,
                         int order, loom_draw_fn draw) {
    loom_kernel *k = c->k;
    if (k->tab_count >= LOOM_MAX_TABS) return;
    k->tabs[k->tab_count++] = (loom_right_tab){ id, title, icon, detail, order, draw, c->plugin };
}

/* The composition root hands the tree over once; after this the kernel never
 * needs a plugin name of its own. */
void loom_kernel_configure(loom_kernel *k, const loom_plugin *const *bundle, int count,
                           const loom_patch *patches, int patch_count) {
    k->bundle = bundle;
    k->bundle_count = count;
    k->patches = patches;
    k->patch_count = patch_count;
    k->instance_count = 0;
    k->dirty = true;
}

/* Rebuild the composition when something changed: every plugin that is on
 * and has its services applies again, in bundle order. */
void loom_sync(loom_kernel *k, loom_app *app) {
    k->app = app;
    if (k->instance_count == 0) {
        for (int i = 0; i < k->bundle_count; i++) {
            k->instances[i].plugin = k->bundle[i];
            k->instances[i].enabled = true;
            k->instances[i].from_patch = false;
            k->instances[i].applied = false;
            k->instances[i].state = k->state_pool[i];
            k->instance_count++;
        }
        for (int i = 0; i < k->patch_count; i++) {
            loom_instance *in = loom_find(k, k->patches[i].id);
            if (!in || k->patches[i].disabled < 0) continue;
            in->enabled = !k->patches[i].disabled;
            in->from_patch = true;
        }
        k->dirty = true;
    }
    if (!k->dirty) return;
    k->dirty = false;
    /* Every registry is rebuilt from what the plugins contribute this time: a
     * count that survived a rebuild would duplicate the draws, the tools or the
     * panes of whoever contributed twice, and a full table would silently drop
     * the next one. */
    k->draw_count = k->hook_count = k->tool_count = k->prompt_count = k->tab_count = 0;
    for (int i = 0; i < k->instance_count; i++) {
        loom_instance *in = &k->instances[i];
        in->pending = false;
        /* A rebuild is a reload, as Cordis treats one: what this plugin applied
         * is given back before the tree moves on, whether it stays on, goes off
         * or finds a service missing. A plugin that holds a file, a thread or a
         * buffer therefore has exactly one place to let go of it. */
        if (in->applied) {
            if (in->plugin->dispose) {
                loom_ctx gone = { k, in->plugin, in->state };
                in->plugin->dispose(&gone);
            }
            in->applied = false;
        }
        if (!in->enabled) continue;
        /* inject: a plugin waits while a service it needs is missing */
        bool ready = true;
        const char *ip = in->plugin->inject;
        if (ip && ip[0]) {
            const char *word;
            int wlen = 0;
            while ((word = loom_next_word(&ip, &wlen))) {
                if (!loom_service_present(k, word, wlen)) {
                    ready = false;
                    break;
                }
            }
        }
        if (!ready) {
            in->pending = true;
            continue;
        }
        /* The state is the plugin's for as long as it is applied, so a rebuild
         * must not leave a field of the last one behind: zero what it declared,
         * and the whole pool for a plugin that declares nothing. LOOM_STATE_FITS
         * in the plugin's own file is what makes the declared number true. */
        int state_bytes = in->plugin->state_size > 0 ? in->plugin->state_size : LOOM_STATE_CAP;
        if (state_bytes > LOOM_STATE_CAP) state_bytes = LOOM_STATE_CAP;
        memset(in->state, 0, (size_t)state_bytes);
        loom_ctx c = { k, in->plugin, in->state };
        if (in->plugin->apply) in->plugin->apply(&c);
        in->applied = true;
        /* a declared prompt section is a contribution, not an imperative call */
        if (in->plugin->prompt && k->prompt_count < LOOM_MAX_PROMPTS)
            k->prompts[k->prompt_count++] = (loom_prompt){ in->plugin->prompt, in->plugin };
    }
    /* draws within a slot go in ascending order: sources, plan, suggestions */
    for (int i = 1; i < k->draw_count; i++) {
        loom_draw cur = k->draws[i];
        int j = i - 1;
        while (j >= 0 && (k->draws[j].slot > cur.slot || (k->draws[j].slot == cur.slot && k->draws[j].order > cur.order))) {
            k->draws[j + 1] = k->draws[j];
            j--;
        }
        k->draws[j + 1] = cur;
    }
}

void loom_draw_slot(cui_ctx *ui, loom_kernel *k, loom_slot slot) {
    for (int i = 0; i < k->draw_count; i++) {
        if (k->draws[i].slot != slot) continue;
        const loom_plugin *p = k->draws[i].owner;
        loom_instance *in = loom_find(k, p->id);
        loom_ctx c = { k, p, in ? in->state : NULL };
        k->draws[i].fn(ui, &c);
    }
}

/* Whether anything draws into a region. The shell asks before it gives a region
 * any room: with the plugin that owns the right column turned off, the column is
 * not drawn at all and the conversation takes the window back. */
bool loom_slot_any(const loom_kernel *k, loom_slot slot) {
    for (int i = 0; i < k->draw_count; i++)
        if (k->draws[i].slot == slot) return true;
    return false;
}

/* The chat service: pre_send may rewrite the draft, then the question is
 * appended and send hooks hear about it. */
bool loom_send(cui_ctx *ui, loom_kernel *k) {
    loom_app *app = k->app;
    loom_send_event ev = { app->draft, (int)sizeof app->draft, true };
    for (int i = 0; i < k->hook_count; i++) {
        if (k->hooks[i].hook != LOOM_HOOK_PRE_SEND) continue;
        loom_instance *in = loom_find(k, k->hooks[i].owner->id);
        loom_ctx c = { k, k->hooks[i].owner, in ? in->state : NULL };
        k->hooks[i].fn(ui, &c, &ev);
        if (!ev.accepted) return false;
    }
    if (app->draft[0] == 0) return false;
    snprintf(app->asked, sizeof app->asked, "%s", app->draft);
    app->draft[0] = 0;
    app->asked_once = true;
    app->started = cui_time(ui);
    for (int i = 0; i < k->hook_count; i++) {
        if (k->hooks[i].hook != LOOM_HOOK_SEND) continue;
        loom_instance *in = loom_find(k, k->hooks[i].owner->id);
        loom_ctx c = { k, k->hooks[i].owner, in ? in->state : NULL };
        k->hooks[i].fn(ui, &c, &ev);
    }
    return true;
}

/* The model seam: the first generate hook to answer wins. No hook, no
 * answer, and the conversation says so. */
bool loom_generate(cui_ctx *ui, loom_kernel *k, loom_reply *out) {
    memset(out, 0, sizeof *out);
    for (int i = 0; i < k->hook_count; i++) {
        if (k->hooks[i].hook != LOOM_HOOK_GENERATE) continue;
        loom_instance *in = loom_find(k, k->hooks[i].owner->id);
        loom_ctx c = { k, k->hooks[i].owner, in ? in->state : NULL };
        k->hooks[i].fn(ui, &c, out);
        if (out->answer) return true;
    }
    return false;
}
