/* models: the model chip, the context meter and the share button. */

#include "core/chat.h"
#include "core/content.h"
#include "core/kernel.h"
#include "infra/config.h"
#include "infra/session.h"

static void models_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    bool live = loom_llm_key()[0] != 0;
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
        loom_draw_slot(ui, c->k, LOOM_SLOT_CHAT_TOOLS);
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

static void models_apply(loom_ctx *c) { loom_add_draw(c, LOOM_SLOT_CHAT_HEAD, 0, models_draw); }

const loom_plugin loom_plugin_models = {
    .id = "models", .inject = "ui chat", .description = "The model chip, the context meter and the share button.",
    .apply = models_apply,
};
