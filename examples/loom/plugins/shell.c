/* shell: the frame, and the only plugin that knows where regions are. */

#include "core/chat.h"
#include "core/kernel.h"
#include "infra/session.h"

static void shell_draw(cui_ctx *ui, loom_ctx *c) {
    loom_kernel *k = c->k;
    loom_app *app = k->app;
    float vw = cui_viewport_size(ui).x;
    /* Both side columns ask the kernel the same question before taking any
     * room: with the plugin that owns one turned off, the region is not there
     * at all and the conversation has the width back. */
    bool has_sidebar = loom_slot_any(k, LOOM_SLOT_SIDEBAR);
    /* The column is a column of the page, not a card over it: below 1180 it has
     * no room, so it takes the fullscreen presentation instead. */
    bool wanted = app->aside_open && loom_slot_any(k, LOOM_SLOT_ASIDE);
    bool docked = vw >= 1180 && wanted && !app->aside_full;
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH, .bg = CUI_COLOR_BACKGROUND) {
        if (!app->narrow && has_sidebar) {
            float left = app->rail ? 56.0f : 268.0f;
            cui_column(ui, .width = CUI_PX(left), .height = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED,
                       .pad = app->rail ? 8 : 10) {
                loom_draw_slot(ui, k, LOOM_SLOT_SIDEBAR);
            }
            cui_separator(ui);
        }
        if (docked) {
            /* A draggable divider, so the column is as wide as the reader wants. */
            cui_split(ui, "shell", &app->aside_ratio, .min_first = 520, .min_second = 280,
                      .width = CUI_FILL, .height = CUI_FILL) {
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                    loom_draw_slot(ui, k, LOOM_SLOT_TOPBAR);
                    loom_draw_slot(ui, k, LOOM_SLOT_CHAT_HEAD);
                    cui_separator(ui);
                    loom_draw_slot(ui, k, LOOM_SLOT_CHAT_BODY);
                    loom_draw_slot(ui, k, LOOM_SLOT_CHAT_FOOT);
                }
                cui_split_next(ui);
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
                    loom_draw_slot(ui, k, LOOM_SLOT_ASIDE);
                }
            }
        } else if (wanted) {
            /* The fullscreen presentation: the panel takes the conversation's
             * place and the whole window, strip first. Below 1180 it is the only
             * presentation there is room for. */
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
                loom_draw_slot(ui, k, LOOM_SLOT_ASIDE);
            }
        } else {
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                loom_draw_slot(ui, k, LOOM_SLOT_TOPBAR);
                loom_draw_slot(ui, k, LOOM_SLOT_CHAT_HEAD);
                cui_separator(ui);
                loom_draw_slot(ui, k, LOOM_SLOT_CHAT_BODY);
                loom_draw_slot(ui, k, LOOM_SLOT_CHAT_FOOT);
            }
        }
    }
    loom_draw_slot(ui, k, LOOM_SLOT_OVERLAY);
    if (app->narrow && has_sidebar) {
        cui_sheet(ui, "Loom", &app->drawer, .side = CUI_SIDE_LEFT, .size = 300) {
            loom_draw_slot(ui, k, LOOM_SLOT_SIDEBAR);
        }
    }
}

static void shell_apply(loom_ctx *c) {
    loom_add_draw(c, LOOM_SLOT_ROOT, 0, shell_draw);
}

const loom_plugin loom_plugin_shell = {
    .id = "shell", .inject = "ui chat", .provides = "layout",
    .description = "The frame: three columns, and the slots the other plugins draw into.",
    .prompt = "You are Loom, a chat assistant in a window built out of plugins.",
    .apply = shell_apply,
};
