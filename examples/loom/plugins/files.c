/* files: what the conversation has to read. */

#include "core/chat.h"
#include "core/kernel.h"

static void files_draw(cui_ctx *ui, loom_ctx *c) {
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

static void files_apply(loom_ctx *c) {
    loom_add_tab(c, "files", "Files", CUI_ICON_FILE_TEXT, "What this conversation has attached or read.", 20, files_draw);
}

const loom_plugin loom_plugin_files = {
    .id = "files", .inject = "ui chat", .description = "The files of the conversation, as a pane of the right sidebar.",
    .apply = files_apply,
};
