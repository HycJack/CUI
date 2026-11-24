/* rightbar: the docked column on the right. */

/* Which panes are showing is window state, not plugin state: a pane that was
 * closed stays registered, so the add menu and the guide are its way back. */

#include "core/chat.h"
#include "core/kernel.h"

#include <stdio.h>
#include <string.h>

static bool tab_showing(const loom_app *app, const loom_right_tab *t) {
    for (int i = 0; i < app->aside_hidden_count; i++)
        if (strcmp(app->aside_hidden[i], t->id) == 0) return false;
    return true;
}

static void tab_show(loom_app *app, const loom_right_tab *t) {
    for (int i = 0; i < app->aside_hidden_count; i++) {
        if (strcmp(app->aside_hidden[i], t->id) != 0) continue;
        memmove(app->aside_hidden[i], app->aside_hidden[i + 1],
                sizeof app->aside_hidden[0] * (size_t)(app->aside_hidden_count - i - 1));
        app->aside_hidden_count--;
        break;
    }
    app->aside_active = t->id;
    app->aside_open = true;
    app->aside_guide = false;
}

/* Closing the last pane closes the column, as it does in the harness: there is
 * never an empty pane to look at, and expanding again seeds the guide. */
static void tab_hide(loom_app *app, loom_kernel *k, const loom_right_tab *t) {
    int showing = 0;
    for (int i = 0; i < k->tab_count; i++) showing += tab_showing(app, &k->tabs[i]);
    if (showing <= 1) {
        app->aside_open = false;
        app->aside_guide = true;
        return;
    }
    if (app->aside_hidden_count < LOOM_MAX_TABS)
        snprintf(app->aside_hidden[app->aside_hidden_count++], sizeof app->aside_hidden[0], "%s", t->id);
    if (app->aside_active && strcmp(app->aside_active, t->id) == 0) app->aside_active = NULL;
}

static const loom_right_tab *tab_active(loom_kernel *k, loom_app *app) {
    if (app->aside_guide) return NULL;
    if (app->aside_active && app->aside_active[0])
        for (int i = 0; i < k->tab_count; i++)
            if (strcmp(k->tabs[i].id, app->aside_active) == 0 && tab_showing(app, &k->tabs[i])) return &k->tabs[i];
    app->aside_active = NULL;
    for (int i = 0; i < k->tab_count; i++)
        if (tab_showing(app, &k->tabs[i])) return &k->tabs[i];
    return NULL;
}

/* The guide: what this column can show, as one card per registered pane type.
 * It is the default page, exactly as the harness seeds a fresh surface. */
static void guide_draw(cui_ctx *ui, loom_ctx *c) {
    loom_kernel *k = c->k;
    loom_app *app = k->app;
    cui_column(ui, .width = CUI_FILL, .gap = 8) {
        cui_text(ui, "Open a pane", .font = CUI_FONT_MEDIUM, .size = 13.5f);
        cui_text(ui, "Every pane here is a plugin. One you close keeps its card here.",
                 .size = 12.5f, .color = CUI_COLOR_TEXT_SECONDARY);
        cui_box(ui, .height = CUI_PX(2)) {}
        for (int i = 0; i < k->tab_count; i++) {
            const loom_right_tab *t = &k->tabs[i];
            bool showing = tab_showing(app, t);
            cui_push_id(ui, t->id);
            if (cui_list_item(ui, t->title, .icon = t->icon, .subtitle = t->detail,
                              .trailing = showing ? "Showing" : "Open")) {
                tab_show(app, t);
            }
            cui_pop_id(ui);
        }
        if (k->tab_count == 0)
            cui_text(ui, "No plugin registered a pane. Turn one on in the plugin manager.",
                     .size = 12.5f, .color = CUI_COLOR_TEXT_SECONDARY);
    }
}

static void rightbar_draw(cui_ctx *ui, loom_ctx *c) {
    loom_kernel *k = c->k;
    loom_app *app = k->app;
    cui_push_id(ui, "rightbar");
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
        /* The strip is the panel's whole top edge: no header row under it. */
        cui_row(ui, .width = CUI_FILL, .gap = 2, .align = CUI_ALIGN_CENTER,
                .pad_x = 8, .pad_y = 6) {
            const loom_right_tab *front = tab_active(k, app);
            /* The chips give way first, so the panel controls never move: a chip
             * in the background is its glyph, the one in front carries its name. */
            for (int i = 0; i < k->tab_count; i++) {
                const loom_right_tab *t = &k->tabs[i];
                if (!tab_showing(app, t)) continue;
                cui_push_id(ui, t->id);
                if (front == t) {
                    if (cui_button(ui, t->title, .icon = t->icon, .size = CUI_SIZE_SM, .variant = CUI_BUTTON_SECONDARY))
                        tab_show(app, t);
                    /* The close control sits beside the name it closes. */
                    char tip[64];
                    snprintf(tip, sizeof tip, "Close %s", t->title);
                    if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = tip)) tab_hide(app, k, t);
                } else if (cui_icon_button(ui, t->icon ? t->icon : CUI_ICON_FILE, .size = CUI_SIZE_SM,
                                           .tooltip = t->title, .color = CUI_COLOR_TEXT_SECONDARY)) {
                    tab_show(app, t);
                }
                cui_pop_id(ui);
            }
            cui_spacer(ui);
            cui_menu(ui, "Add a pane", .icon_only = true, .icon = CUI_ICON_PLUS) {
                int closed = 0;
                for (int i = 0; i < k->tab_count; i++) {
                    const loom_right_tab *t = &k->tabs[i];
                    if (tab_showing(app, t)) continue;
                    closed++;
                    if (cui_menu_item(ui, t->title, .icon = t->icon)) tab_show(app, t);
                }
                if (closed == 0) cui_menu_label(ui, "Every pane is already open");
                cui_menu_separator(ui);
                if (cui_menu_item(ui, "Guide", .icon = CUI_ICON_LIST)) {
                    app->aside_guide = true;
                    app->aside_open = true;
                }
            }
            /* Below 1180 there is no room to dock, so the switch is the way back
             * to the conversation instead of a presentation change. */
            bool can_dock = cui_viewport_size(ui).x >= 1180.0f;
            if (cui_icon_button(ui, CUI_ICON_MAXIMIZE_2, .size = CUI_SIZE_SM,
                                .tooltip = !can_dock ? "Back to the conversation" : app->aside_full ? "Dock the column" : "Fullscreen",
                                .color = app->aside_full && can_dock ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_SECONDARY)) {
                if (can_dock) app->aside_full = !app->aside_full;
                else app->aside_open = false;
            }
            if (cui_icon_button(ui, CUI_ICON_PANEL_LEFT, .size = CUI_SIZE_SM, .tooltip = "Hide sidebar",
                                .shortcut = "Ctrl B"))
                app->aside_open = false;
        }
        cui_separator(ui);
        cui_scroll(ui, .id = "aside", .width = CUI_FILL, .height = CUI_FILL, .fade_edges = true) {
            /* A reading width, so a fullscreen pane does not set 1300pt lines. */
            cui_column(ui, .width = CUI_FILL, .max_width = 760, .pad = 14, .gap = 12) {
                const loom_right_tab *front = tab_active(k, app);
                if (front && front->draw) front->draw(ui, c);
                else guide_draw(ui, c);
            }
        }
    }
    cui_pop_id(ui);
}

/* The way back in while the column is hidden: one button in the conversation
 * header's corner, the collapse glyph mirrored by its tooltip. */
static void rightbar_head_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    bool hidden = !app->aside_open || app->narrow;
    if (!hidden) return;
    if (cui_icon_button(ui, CUI_ICON_PANEL_LEFT, .tooltip = "Show sidebar", .shortcut = "Ctrl B")) {
        app->aside_open = true;
        app->aside_full = app->narrow;   /* narrow windows open it fullscreen */
    }
}

static void rightbar_apply(loom_ctx *c) {
    loom_add_draw(c, LOOM_SLOT_ASIDE, 0, rightbar_draw);
    loom_add_draw(c, LOOM_SLOT_CHAT_TOOLS, 0, rightbar_head_draw);
}

const loom_plugin loom_plugin_rightbar = {
    .id = "rightbar", .inject = "ui chat",
    .description = "The docked column on the right: the pane strip, the guide and the panel controls.",
    .apply = rightbar_apply,
};
