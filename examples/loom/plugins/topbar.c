/* topbar: the title and the way into the plugin manager. */

/* The top edge names the conversation that is open, the way the harness's
 * conversation header does, and carries the way into the plugin manager. */

#include "core/chat.h"
#include "core/content.h"
#include "core/kernel.h"
#include "infra/config.h"

static void topbar_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    bool live = loom_llm_key()[0] != 0;
    const loom_chat_row *rows = app->chat < LOOM_CHATS_TODAY
                                    ? &loom_chats_today[app->chat]
                                    : &loom_chats_week[app->chat - LOOM_CHATS_TODAY];
    cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 10, .gap = 10, .align = CUI_ALIGN_CENTER) {
        cui_text(ui, rows->title, .font = CUI_FONT_MEDIUM, .size = 14.5f, .nowrap = true);
        if (live) cui_badge(ui, "live", .tone = CUI_TONE_SUCCESS, .size = CUI_SIZE_SM, .dot = true);
        cui_spacer(ui);
        if (cui_icon_button(ui, CUI_ICON_SETTINGS, .tooltip = live ? "Model settings" : "Connect a model")) app->settings_open = true;
        if (cui_button(ui, "Plugins", .icon = CUI_ICON_LAYERS, .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM)) app->plugins_open = true;
    }
}

static void topbar_apply(loom_ctx *c) { loom_add_draw(c, LOOM_SLOT_TOPBAR, 0, topbar_draw); }

const loom_plugin loom_plugin_topbar = {
    .id = "topbar", .inject = "ui chat", .description = "The title bar and the way into the plugin manager.",
    .apply = topbar_apply,
};
