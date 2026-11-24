/* Loom, assembled from plugins.
 *
 * The assistant example with no interface written into the app: a kernel of
 * about three hundred lines owns the frame, and every piece you can see - the
 * sidebar, the chat list, the reasoning block, the tool call card, the sources,
 * the plan, the composer, the model chip, the plugin manager - is a plugin that
 * registered itself. The design follows DeepSeek Harness (a Cordis host):
 *
 *   loom_plugin     the module shape: id, inject, provides, a system prompt
 *                   section, per plugin state, apply and dispose
 *   loom_ctx        what apply receives: the services it can register into
 *   loom_patches    cordis.patch.yml in C: one line per plugin to disable
 *   loom_slots      named regions the shell draws; plugins add into them
 *   loom_hooks      the request waterfall: pre_send, send, generate, after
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
 * %APPDATA%\Loom\llm.json, streams a chat completion, runs the tools the model
 * asks for and appends the result to the same text the scripted responder
 * writes. With no key it declines, and `mock-llm` answers instead, so the demo
 * still runs offline.
 *
 * The files, in the order they matter:
 *
 *   core/kernel      the plugin system: slots, hooks, instances, the waterfall
 *   core/chat        the state a plugin reads and writes; no interface
 *   core/content     the demo's words, so several plugins agree on them
 *   infra/           the parts that are not the UI: JSON, the config file, the
 *                    engine that outlives a rebuild, the request and its thread
 *   plugins/         one file per module, each exporting one descriptor
 *   app              the composition root: the bundle, the patches, the frame
 */
#include "app.h"

#include <cui/cui_app.h>

int main(void) {
    loom_init();
    return cui_app_run(&(cui_app_desc){ .title = "Loom", .width = 1440, .height = 900,
                                        .theme = CUI_THEME_DARK, .accent = CUI_ACCENT_NEUTRAL },
                       loom_frame, loom_app_state());
}
