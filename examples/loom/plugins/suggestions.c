/* suggestions: the try-asking prompts, as a pane. */

#include "core/chat.h"
#include "core/kernel.h"

#include <stdio.h>

static void suggestions_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    cui_push_id(ui, "suggestions");
    static const cui_prompt_suggestion sugg[] = {
        { CUI_ICON_CHART_BAR, "Compare with last quarter", "Revenue, churn and costs" },
        { CUI_ICON_LIST_CHECKS, "Turn this into a checklist", NULL },
        { CUI_ICON_GLOBE, "Find the sources behind this", NULL },
    };
    int pick = cui_prompt_suggestions(ui, "sugg", sugg, 3, .columns = 1);
    if (pick >= 0) snprintf(app->draft, sizeof app->draft, "%s", sugg[pick].title);
    cui_pop_id(ui);
}

static void suggestions_apply(loom_ctx *c) {
    loom_add_tab(c, "ideas", "Ideas", CUI_ICON_CHART_BAR, "Openers to try on this conversation.", 30, suggestions_draw);
}

const loom_plugin loom_plugin_suggestions = {
    .id = "suggestions", .inject = "ui chat", .description = "The try-asking prompts, as a pane of the right sidebar.",
    .apply = suggestions_apply,
};
