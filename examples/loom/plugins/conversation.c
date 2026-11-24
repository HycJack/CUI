/* conversation: the messages, and what a reply looks like as it arrives. */

/* The turn already on screen when the window opens. It is the conversation's
 * own history, not something a provider generated, so it is drawn as data. */

#include "core/chat.h"
#include "core/content.h"
#include "core/kernel.h"
#include "infra/session.h"
#include "infra/worker.h"

static void seed_answer(cui_ctx *ui, loom_app *app) {
    cui_reasoning(ui, "think", .thinking = false, .seconds = 6) {
        cui_text(ui, "This is about perceived speed. Two parts: how little work a frame does, and how fast input reaches the screen.",
                 .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
        cui_text(ui, "Find sources on retained against immediate mode, text rendering cost and interface motion.",
                 .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
    }
    cui_tool_call(ui, "search", "web_search", .icon = CUI_ICON_GLOBE, .detail = "immediate mode gui performance",
                  .status = CUI_TASK_DONE, .seconds = 1.4f,
                  .input = "{\"query\": \"immediate mode gui performance\", \"limit\": 5}",
                  .output = "{\"results\": 3, \"took_ms\": 1380}");
    cui_text(ui, loom_answer_text, .size = 15);
    cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
        for (int k = 0; k < 3; k++) cui_citation(ui, k + 1, &loom_sources[k]);
    }
    cui_source_list(ui, "sources-seed", loom_sources, 3);
    cui_response_actions(ui, "actions-seed", .copy_text = loom_answer_text, .vote = &app->vote);
}

/* One answer. `live` is the turn being asked now: it goes through the
 * responder plugins, which either script it or stream it from a model. */
static void answer_block(cui_ctx *ui, loom_ctx *c, float t, bool live) {
    loom_app *app = c->k->app;
    if (!live) {
        seed_answer(ui, app);
        return;
    }
    loom_reply reply;
    if (!loom_generate(ui, c->k, &reply)) {
        cui_card(ui, .pad = 14, .gap = 8) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, CUI_ICON_TRIANGLE_ALERT, 15, CUI_COLOR_WARNING);
                cui_text(ui, "No responder plugin is enabled.", .font = CUI_FONT_MEDIUM, .size = 13.5f, .width = CUI_FILL);
            }
            cui_text(ui, "The conversation asked through the generate hook and nothing answered. Turn `llm` or `mock-llm` back on in the plugin manager.",
                     .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_button(ui, "Open plugins", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_OUTLINE)) app->plugins_open = true;
        }
        return;
    }
    /* A provider that failed says so where the answer would be, with the two
     * things that fix it: the settings, and asking again. */
    if (reply.failed) {
        cui_card(ui, .pad = 14, .gap = 8) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, CUI_ICON_TRIANGLE_ALERT, 15, CUI_COLOR_WARNING);
                cui_text(ui, "The model did not answer.", .font = CUI_FONT_MEDIUM, .size = 13.5f, .width = CUI_FILL);
            }
            cui_text(ui, reply.error && reply.error[0] ? reply.error : "No message came back.",
                     .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_row(ui, .gap = 8) {
                if (cui_button(ui, "Open settings", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_OUTLINE)) app->settings_open = true;
                if (cui_button(ui, "Try again", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_OUTLINE))
                    app->started = cui_time(ui), app->reask = true, loom_llm_start(c->k, cui_time(ui));
            }
        }
        return;
    }
    bool streaming = reply.streaming;
    bool have_text = reply.answer && reply.answer[0] != 0;
    bool thinking = reply.live_text ? (streaming && !have_text) : (t < reply.think_at);
    bool have_reasoning = reply.reasoning && reply.reasoning[0] != 0;
    /* Reasoning is drawn when there is some. The scripted reply always has;
     * a model only when it returns reasoning_content. */
    if (have_reasoning || !reply.live_text) {
        cui_reasoning(ui, "think", .thinking = thinking,
                      .seconds = reply.live_text ? (float)(cui_time(ui) - (g_engine.started > 0 ? g_engine.started : cui_time(ui)))
                                                 : (thinking ? t : reply.think_at)) {
            if (have_reasoning) cui_text(ui, reply.reasoning, .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
            else {
                cui_text(ui, "This is about perceived speed. Two parts: how little work a frame does, and how fast input reaches the screen.",
                         .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
                cui_text(ui, "Find sources on retained against immediate mode, text rendering cost and interface motion.",
                         .size = 13.5f, .color = CUI_COLOR_TEXT_SECONDARY);
            }
        }
    }
    /* Tool calls the model actually made, with what the tool actually said. */
    if (reply.tool_count > 0) {
        for (int i = 0; i < reply.tool_count; i++) {
            const loom_tool_event *e = &reply.tools[i];
            cui_tool_call(ui, e->name, e->name, .icon = CUI_ICON_TERMINAL, .detail = e->args,
                          .status = e->failed ? CUI_TASK_FAILED : e->running ? CUI_TASK_RUNNING : CUI_TASK_DONE,
                          .seconds = e->running ? 0.0f : e->seconds, .input = e->args, .output = e->result);
        }
    } else if (!reply.live_text && (!live || t > reply.tool_at)) {
        cui_task_status st = live && t < reply.tool_done_at ? CUI_TASK_RUNNING : CUI_TASK_DONE;
        cui_tool_call(ui, "search", "web_search", .icon = CUI_ICON_GLOBE, .detail = "immediate mode gui performance", .status = st,
                      .seconds = st == CUI_TASK_DONE ? 1.4f : t - reply.tool_at,
                      .input = "{\"query\": \"immediate mode gui performance\", \"limit\": 5}",
                      .output = "{\"results\": 3, \"took_ms\": 1380}");
    }
    if (reply.live_text) {
        if (have_text) cui_markdown(ui, "answer", reply.answer, .size = 15, .streaming = streaming);
        if (streaming) {
            cui_agent_status(ui, have_text ? "Writing" : "Waiting for the first token", .status = CUI_TASK_RUNNING,
                             .seconds = (float)(cui_time(ui) - (g_engine.started > 0 ? g_engine.started : cui_time(ui))));
        } else if (reply.stopped && !have_text) {
            cui_agent_status(ui, "Stopped", .status = CUI_TASK_DONE);
        } else if (have_text) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                for (int k = 0; k < reply.source_count && k < 3; k++) cui_citation(ui, k + 1, &reply.sources[k]);
            }
            cui_source_list(ui, "sources", reply.sources, reply.source_count);
            int act = cui_response_actions(ui, "actions", .copy_text = reply.answer, .vote = &app->vote);
            if (act & CUI_RESPONSE_REGENERATE) app->started = cui_time(ui), app->reask = true, loom_llm_start(c->k, cui_time(ui));
            if (act & CUI_RESPONSE_SHARE) cui_toast(ui, "Link copied", .tone = CUI_TONE_SUCCESS);
        }
        return;
    }
    if (live && t > reply.think_at && t < reply.answer_at)
        cui_agent_status(ui, "Reading 3 sources", .status = CUI_TASK_RUNNING, .seconds = t - reply.think_at);
    if (!live || t > reply.answer_at) {
        if (live) cui_typewriter(ui, "answer", reply.answer, .size = 15, .speed = 140, .caret = true);
        else cui_text(ui, reply.answer, .size = 15);
        if (!live || t > reply.cite_at) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                for (int k = 0; k < reply.source_count && k < 3; k++) cui_citation(ui, k + 1, &reply.sources[k]);
            }
            cui_source_list(ui, "sources", reply.sources, reply.source_count);
            int act = cui_response_actions(ui, "actions", .copy_text = reply.answer, .vote = &app->vote);
            if (act & CUI_RESPONSE_REGENERATE) app->started = cui_time(ui);
            if (act & CUI_RESPONSE_SHARE) cui_toast(ui, "Link copied", .tone = CUI_TONE_SUCCESS);
        }
    }
}

static void conversation_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    double now = cui_time(ui);
    float t = app->started >= 0 ? (float)(now - app->started) : 99;
    cui_push_id(ui, "conversation");
    /* Follow the answer while it arrives. The target is re-pinned every frame
     * because the scroll clamps to the height it measured last frame, and a
     * streamed answer can arrive for as long as the model needs. */
    if (app->asked_once) {
        loom_reply probe;
        bool have = loom_generate(ui, c->k, &probe);
        bool arriving = have && (probe.live_text ? probe.streaming : t < probe.total);
        /* The last thing an answer does is grow a card (sources, actions, or
         * the error), and that happens after the final token, so keep the
         * newest line in view for a moment past the end. */
        if (arriving) app->settle = now + 0.6;
        if (arriving || now < app->settle) cui_scroll_to(ui, "chat", 1e6f);
    }
    cui_scroll(ui, .id = "chat", .width = CUI_FILL, .height = CUI_FILL, .fade_edges = true) {
        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = app->narrow ? 12 : 24, .pad_y = app->narrow ? 16 : 24) {
            cui_column(ui, .width = CUI_FILL, .max_width = app->narrow ? 0.0f : 760.0f, .gap = 14) {
                cui_chat_message(ui, loom_opening_question, .mine = true);
                cui_push_id(ui, "first");
                answer_block(ui, c, t, false);
                cui_pop_id(ui);
                /* Every later turn, in order. The last one is the question
                 * being asked now, so it is drawn with its answer below.
                 *
                 * Static, not a local: a node paints itself when the frame
                 * ends, after this function has returned, and text it was
                 * handed is read back then. A copy on the stack is gone by
                 * that point, so an older answer painted whatever happened to
                 * be there — with UTF-8 that is a half character, which reads
                 * as noise. (CUI copies the text into frame memory now, so a
                 * local works too; this does not depend on that.) */
                static loom_reply hist;
                int turns = loom_generate(ui, c->k, &hist) ? hist.turn_count : 0;
                for (int i = 0; i + 1 < turns; i++) {
                    cui_push_id_int(ui, 100 + i);
                    if (hist.turns[i].mine) {
                        cui_gap(ui, 12);
                        cui_chat_message(ui, hist.turns[i].text, .mine = true);
                    } else {
                        cui_markdown(ui, "history", hist.turns[i].text, .size = 15);
                    }
                    cui_pop_id(ui);
                }
                if (app->asked_once) {
                    cui_gap(ui, 12);
                    cui_chat_message(ui, app->asked, .mine = true);
                    cui_push_id(ui, "second");
                    answer_block(ui, c, t, true);
                    cui_pop_id(ui);
                }
            }
        }
    }
    cui_pop_id(ui);
}

static void conversation_apply(loom_ctx *c) { loom_add_draw(c, LOOM_SLOT_CHAT_BODY, 0, conversation_draw); }

const loom_plugin loom_plugin_conversation = {
    .id = "conversation", .inject = "ui chat generate",
    .description = "The message list, the reasoning block, the tool call card and the answer.",
    .apply = conversation_apply,
};
