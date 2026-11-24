/* composer: the draft, the attachments, the send. */

/* With a key configured the picker names the model that actually answers, so
 * it never offers something the app would not call. */

#include "core/chat.h"
#include "core/content.h"
#include "core/kernel.h"
#include "infra/config.h"
#include "infra/session.h"
#include "infra/worker.h"

static const cui_model *loom_models_now(int *count) {
    static cui_model live;
    if (loom_llm_key()[0]) {
        live.name = g_llm.model;
        live.detail = "the model in the settings";
        live.badge = NULL;
        live.icon = CUI_ICON_ZAP;
        *count = 1;
        return &live;
    }
    *count = 3;
    return loom_models;
}

static void composer_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    double t = app->started >= 0 ? cui_time(ui) - app->started : 99;
    /* One source of truth for "an answer is arriving": the engine when a model
     * is connected, the scripted timeline when there is none. */
    bool busy = app->asked_once && (loom_llm_key()[0] ? g_engine.busy : t < 7.5);
    int model_count = 0;
    const cui_model *models = loom_models_now(&model_count);
    if (app->model >= model_count) app->model = 0;
    cui_push_id(ui, "composer");
    cui_column(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = app->narrow ? 12 : 24, .pad_bottom = app->narrow ? 12 : 20) {
        cui_column(ui, .width = CUI_FILL, .max_width = app->narrow ? 0.0f : 760.0f, .gap = 8) {
            int ev = cui_chat_composer(ui, "composer", app->draft, sizeof app->draft, .placeholder = "Ask a follow up", .busy = busy,
                                       .attachments = app->files, .attachment_count = app->file_count, .removed = &app->removed,
                                       .models = models, .model_count = model_count, .model = &app->model);
            if (ev & CUI_COMPOSER_SEND) loom_send(ui, c->k);
            if (ev & CUI_COMPOSER_STOP) {
                if (loom_llm_key()[0]) loom_llm_cancel();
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

static void composer_apply(loom_ctx *c) { loom_add_draw(c, LOOM_SLOT_CHAT_FOOT, 0, composer_draw); }

const loom_plugin loom_plugin_composer = {
    .id = "composer", .inject = "ui chat send",
    .description = "The input box, the attachments and the send button.",
    .apply = composer_apply,
};
