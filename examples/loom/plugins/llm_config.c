/* llm-config: where the model is, as a dialog, with a test that proves it. */

#include "core/chat.h"
#include "core/kernel.h"
#include "infra/config.h"
#include "infra/json.h"
#include "infra/platform.h"
#include "infra/session.h"
#include "infra/stream.h"
#include "infra/worker.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct llm_config_state {
    bool was_open;
    bool key_on_open;              /* so a key added or removed reloads the tree */
    int tab;
    char test[300];
    bool test_ok;
} llm_config_state;

LOOM_STATE_FITS(llm_config_state);

typedef struct loom_probe { volatile bool busy; bool ok; char result[300]; } loom_probe;

static loom_probe g_probe;

#ifdef _WIN32
DWORD WINAPI loom_probe_worker(LPVOID param) {
    loom_job *job = param;
    char body[2048];
    loom_sb b = { body, 0, (int)sizeof body };
    loom_sb_puts(&b, "{\"model\":");
    loom_sb_json(&b, job->cfg.model);
    loom_sb_puts(&b, ",\"stream\":false,\"max_tokens\":24,\"messages\":[{\"role\":\"user\","
                     "\"content\":\"Reply with the single word: ok\"}]}");
    bool sent = loom_http(job, body, b.len);
    loom_lock();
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
    g_engine.state = LOOM_NET_IDLE;
    loom_unlock();
    free(job);
    g_probe.busy = false;
    return 0;
}
#endif

static void loom_probe_start(void) {
    const char *key = loom_llm_key();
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
    loom_job *job = (loom_job *)calloc(1, sizeof *job);
    if (!job) return;
    job->cfg = g_llm;
    snprintf(job->key, sizeof job->key, "%s", key);
    g_probe.busy = true;
    HANDLE th = CreateThread(NULL, 0, loom_probe_worker, job, 0, NULL);
    if (th) CloseHandle(th);
    else { g_probe.busy = false; free(job); }
#else
    snprintf(g_probe.result, sizeof g_probe.result, "The transport is Windows only.");
#endif
}

/* Saving can turn a key on or off, and that decides which plugin answers and
 * which tools the request carries, so a composition built around the old answer
 * is stale. Cordis reloads a dependent the same way when a service it injects
 * appears or goes away; here the service is `responder` and the key is what
 * makes one of its two providers answer. */
static void llm_config_saved(loom_kernel *k, llm_config_state *st) {
    loom_llm_config_save();
    bool key = loom_llm_key()[0] != 0;
    if (key == st->key_on_open) return;
    st->key_on_open = key;
    k->dirty = true;
}

static void llm_config_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    llm_config_state *st = c->state;
    if (!st->was_open && app->settings_open) {
        st->test[0] = 0;
        st->key_on_open = loom_llm_key()[0] != 0;
        g_probe.result[0] = 0;
    }
    if (app->settings_open) {
        /* The real path, so the dialog can say where the file actually is. */
        static char where[700];
        char dir[512];
        loom_config_dir(dir, sizeof dir);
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
                    bool have = loom_llm_key()[0] != 0;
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
                    loom_probe_start();
                if (cui_button(ui, "Done", .size = CUI_SIZE_SM)) {
                    app->settings_open = false;
                    llm_config_saved(c->k, st);
                }
            }
        }
    }
    if (st->was_open && !app->settings_open) llm_config_saved(c->k, st);
    st->was_open = app->settings_open;
}

static void llm_config_apply(loom_ctx *c) { loom_add_draw(c, LOOM_SLOT_OVERLAY, 10, llm_config_draw); }

const loom_plugin loom_plugin_llm_config = {
    .id = "llm-config", .inject = "ui registry", .provides = "config",
    .description = "The model settings: base URL, key, model, temperature, and a test that proves them.",
    .state_size = (int)sizeof(llm_config_state),
    .apply = llm_config_apply,
};
