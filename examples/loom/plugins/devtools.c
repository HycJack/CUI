/* devtools: the plugin manager, which is itself a plugin. */

#include "core/chat.h"
#include "core/kernel.h"
#include "infra/fonts.h"
#include "infra/session.h"

#include <stdio.h>

typedef struct devtools_state {
    int tab;
} devtools_state;

LOOM_STATE_FITS(devtools_state);

static void devtools_plugins_page(cui_ctx *ui, loom_ctx *c) {
    loom_kernel *k = c->k;
    for (int i = 0; i < k->instance_count; i++) {
        loom_instance *in = &k->instances[i];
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
                if (in->plugin->provides && in->plugin->provides[0]) {
                    char line[128];
                    snprintf(line, sizeof line, "provides: %s", in->plugin->provides);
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
    /* The one setting that decides whether Chinese, Japanese and Korean draw at
     * all: the face borrowed from the system for the glyphs Inter has none of. */
    const char *face = loom_fonts_face();
    char face_line[600];   /* a path, plus the label */
    snprintf(face_line, sizeof face_line, "CJK face: %s", face ? face : "none on this system");
    cui_text(ui, face_line, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED, .font = CUI_FONT_MONO, .nowrap = true);
}

static void devtools_prompt_page(cui_ctx *ui, loom_ctx *c) {
    loom_kernel *k = c->k;
    if (k->prompt_count == 0) cui_text(ui, "No plugin contributes a prompt section.", .size = 13, .color = CUI_COLOR_TEXT_MUTED);
    for (int i = 0; i < k->prompt_count; i++) {
        cui_column(ui, .width = CUI_FILL, .gap = 2, .pad = 10, .radius = 10, .bg = CUI_COLOR_SURFACE_MUTED) {
            cui_text(ui, k->prompts[i].owner->id, .font = CUI_FONT_MONO, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
            cui_text(ui, k->prompts[i].text, .size = 12.5f);
        }
    }
}

static void devtools_tools_page(cui_ctx *ui, loom_ctx *c) {
    loom_kernel *k = c->k;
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

static void devtools_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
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

static void devtools_apply(loom_ctx *c) { loom_add_draw(c, LOOM_SLOT_OVERLAY, 0, devtools_draw); }

const loom_plugin loom_plugin_devtools = {
    .id = "devtools", .inject = "ui registry", .description = "The plugin manager: what is in the composition, and switches for it.",
    .pinned = true,
    .state_size = (int)sizeof(devtools_state),
    .apply = devtools_apply,
};
