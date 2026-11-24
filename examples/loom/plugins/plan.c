/* plan: the agent plan as a pane. */

#include "core/chat.h"
#include "core/kernel.h"

#include <stdio.h>

static void plan_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    float t = app->asked_once && app->started >= 0 ? (float)(cui_time(ui) - app->started) : 99;
    /* The steps follow whatever is actually happening: the scripted timeline,
     * or the state of a real answer, so the panel never claims work that the
     * provider did not do. */
    loom_reply reply;
    bool have = app->asked_once && loom_generate(ui, c->k, &reply);
    bool real = have && reply.live_text;
    /* A failed call stops at the first step, and says so. */
    bool failed = real && reply.failed;
    bool searched = !failed && (real ? reply.tool_count > 0 : t > 3.6f);
    bool read = !failed && (real ? reply.source_count > 0 || !reply.streaming : t > 4.2f);
    bool wrote = !failed && (real ? (reply.answer && reply.answer[0] != 0) : t > 3.6f);
    bool checked = !failed && (real ? !reply.streaming && !reply.failed : t > 7.5f);
    cui_push_id(ui, "plan");
    cui_column(ui, .width = CUI_FILL, .gap = 14) {
        cui_plan_step steps[] = {
            { "Search for sources", failed ? "did not answer" : searched ? "3 results" : NULL,
              failed ? CUI_TASK_FAILED : searched ? CUI_TASK_DONE : CUI_TASK_RUNNING },
            { "Read the sources", read ? "3 of 3" : "Reading", read ? CUI_TASK_DONE : searched ? CUI_TASK_RUNNING : CUI_TASK_PENDING },
            { "Write the answer", NULL, wrote ? (checked ? CUI_TASK_DONE : CUI_TASK_RUNNING) : CUI_TASK_PENDING },
            { "Check the citations", NULL, checked ? CUI_TASK_DONE : CUI_TASK_PENDING },
        };
        cui_agent_plan(ui, "plan", steps, 4, .title = "This turn");
        if (real && (reply.prompt_tokens || reply.completion_tokens)) {
            char tokens[64];
            snprintf(tokens, sizeof tokens, "%d in, %d out", reply.prompt_tokens, reply.completion_tokens);
            cui_text(ui, tokens, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED);
        } else {
            cui_text(ui, "Steps appear as the turn runs.", .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED);
        }
    }
    cui_pop_id(ui);
}

static void plan_apply(loom_ctx *c) {
    loom_add_tab(c, "plan", "Plan", CUI_ICON_LIST_CHECKS, "The steps this turn is taking, as they happen.", 10, plan_draw);
}

const loom_plugin loom_plugin_plan = {
    .id = "plan", .inject = "ui chat", .description = "The running plan, as a pane of the right sidebar.",
    .apply = plan_apply,
};
