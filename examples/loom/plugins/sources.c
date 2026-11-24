/* sources: the citations pane. */

/* The chip carries the pane's name, so the body starts with the content. */

#include "core/chat.h"
#include "core/content.h"
#include "core/kernel.h"

#include <stdio.h>

static void sources_draw(cui_ctx *ui, loom_ctx *c) {
    loom_reply reply;
    if (!loom_generate(ui, c->k, &reply)) return;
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

static void sources_apply(loom_ctx *c) {
    loom_add_tab(c, "sources", "Sources", CUI_ICON_GLOBE, "Every link the answer cited, one card each.", 0, sources_draw);
}

const loom_plugin loom_plugin_sources = {
    .id = "sources", .inject = "ui chat generate",
    .description = "The citations the answer used, as a pane of the right sidebar.",
    .prompt = "Cite the sources you used, one link per claim.",
    .apply = sources_apply,
};
