/* sidebar: the brand, New chat, the chat list, the settings seat. */

/* A column and a rail show the same things: the rail drops the text and keeps
 * the controls, which is all a narrow window has room for. */

#include "core/chat.h"
#include "core/content.h"
#include "core/kernel.h"
#include "infra/config.h"

#include <string.h>

static void chat_new(loom_app *app) {
    app->asked_once = false;
    app->started = -1;
    app->settle = 0;
    app->draft[0] = 0;
}

/* The search box narrows the list the way the harness's session search does:
 * a substring of the title, case ignored. */
static bool chat_matches(const loom_app *app, const char *title) {
    if (!app->filter[0]) return true;
    char hay[128], needle[64];
    size_t n = 0;
    for (const char *p = title; *p && n + 1 < sizeof hay; p++) hay[n++] = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    hay[n] = 0;
    n = 0;
    for (const char *p = app->filter; *p && n + 1 < sizeof needle; p++) needle[n++] = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    needle[n] = 0;
    return strstr(hay, needle) != NULL;
}

static int chats_draw(cui_ctx *ui, loom_app *app) {
    int any = 0;
    int index = 0;
    for (int group = 0; group < 2; group++) {
        const loom_chat_row *rows = group == 0 ? loom_chats_today : loom_chats_week;
        int count = group == 0 ? LOOM_CHATS_TODAY : LOOM_CHATS_WEEK;
        int shown = 0;
        for (int i = 0; i < count; i++)
            if (chat_matches(app, rows[i].title)) shown++;
        if (!shown) { index += count; continue; }
        cui_nav_section(ui, group == 0 ? "Today" : "Previous 7 days");
        for (int i = 0; i < count; i++, index++) {
            if (!chat_matches(app, rows[i].title)) continue;
            any++;
            cui_push_id_int(ui, index);
            if (cui_list_item(ui, rows[i].title, .icon = CUI_ICON_MESSAGE_SQUARE, .trailing = rows[i].ago,
                              .selected = app->chat == index)) {
                app->chat = index;
                app->drawer = false;
            }
            cui_pop_id(ui);
        }
    }
    if (!any) cui_text(ui, "No chat matches that.", .size = 12.5f, .color = CUI_COLOR_TEXT_MUTED);
    return any;
}

static void sidebar_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    bool live = loom_llm_key()[0] != 0;
    cui_push_id(ui, "sidebar");
    if (app->rail) {
        /* 56pt rail: the mark expands the column, then the controls only. */
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
            if (cui_icon_button(ui, CUI_ICON_LAYERS, .tooltip = "Loom: expand the sidebar", .shortcut = "Ctrl B"))
                app->rail = false;
            cui_separator(ui);
            if (cui_icon_button(ui, CUI_ICON_SQUARE_PEN, .tooltip = "New chat", .shortcut = "Ctrl N")) chat_new(app);
            if (cui_icon_button(ui, CUI_ICON_SEARCH, .tooltip = "Search chats")) app->rail = false;
            for (int i = 0; i < LOOM_CHATS_TODAY && i < 3; i++) {
                cui_push_id_int(ui, i);
                if (cui_icon_button(ui, CUI_ICON_MESSAGE_SQUARE, .tooltip = loom_chats_today[i].title,
                                    .color = app->chat == i ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_SECONDARY))
                    app->chat = i;
                cui_pop_id(ui);
            }
            cui_spacer(ui);
            if (cui_icon_button(ui, CUI_ICON_SETTINGS, .tooltip = live ? "Model settings" : "Connect a model")) app->settings_open = true;
            cui_avatar(ui, "Mara Quinn", .size = 28);
        }
        cui_pop_id(ui);
        return;
    }
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 4) {
        /* The brand row: the mark and the name, then the collapse control. */
        cui_row(ui, .gap = 8, .pad_x = 4, .pad_top = 2, .pad_bottom = 8, .align = CUI_ALIGN_CENTER) {
            cui_box(ui, .width = CUI_PX(26), .height = CUI_PX(26), .radius = 8, .bg = CUI_COLOR_ACCENT, .dir = CUI_STACK,
                    .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
                cui_text(ui, "M", .font = CUI_FONT_DISPLAY, .size = 15, .color = CUI_COLOR_ACCENT_FOREGROUND, .line_height = 1.0f);
            }
            cui_text(ui, "Loom", .font = CUI_FONT_MEDIUM, .size = 14.5f, .width = CUI_FILL, .nowrap = true);
            if (cui_icon_button(ui, CUI_ICON_PANEL_LEFT, .size = CUI_SIZE_SM, .tooltip = "Collapse sidebar",
                                .shortcut = "Ctrl B"))
                app->rail = true;
        }
        if (cui_button(ui, "New chat", .icon = CUI_ICON_SQUARE_PEN, .variant = CUI_BUTTON_SECONDARY,
                       .size = CUI_SIZE_SM, .full_width = true, .shortcut = "Ctrl N"))
            chat_new(app);
        cui_search(ui, "chats-filter", app->filter, sizeof app->filter, .placeholder = "Search chats",
                   .icon = CUI_ICON_SEARCH, .size = CUI_SIZE_SM, .clearable = true);
        cui_box(ui, .height = CUI_PX(2)) {}
        /* The list is the only part that scrolls, so the seat below never moves. */
        cui_scroll(ui, .id = "chats", .width = CUI_FILL, .height = CUI_FILL, .fade_edges = true) {
            cui_column(ui, .width = CUI_FILL, .gap = 2) { chats_draw(ui, app); }
        }
        /* Bottom-pinned: usage, then the settings seat, then the account. */
        cui_separator(ui);
        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 2) {
            cui_icon(ui, CUI_ICON_ZAP, 13, CUI_COLOR_ACCENT);
            cui_text(ui, "4,210 of 10,000 this month", .size = 11.5f, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
        }
        cui_progress(ui, 0.42f, .height = 5);
        if (cui_list_item(ui, "Settings", .icon = CUI_ICON_SETTINGS, .trailing = "Ctrl ,"))
            app->settings_open = true;
        cui_user_menu(ui, "Mara Quinn", .detail = "mara@loom.dev", .status = "online") {
            cui_menu_item(ui, "Settings", .icon = CUI_ICON_SETTINGS);
            cui_menu_item(ui, "Keyboard shortcuts", .icon = CUI_ICON_KEYBOARD);
            cui_menu_separator(ui);
            cui_menu_item(ui, "Log out", .icon = CUI_ICON_LOG_OUT);
        }
    }
    cui_pop_id(ui);
}

static void sidebar_apply(loom_ctx *c) { loom_add_draw(c, LOOM_SLOT_SIDEBAR, 0, sidebar_draw); }

const loom_plugin loom_plugin_sidebar = {
    .id = "sidebar", .inject = "ui chat", .description = "The left column: the brand, the chat list and the account.",
    .apply = sidebar_apply,
};
