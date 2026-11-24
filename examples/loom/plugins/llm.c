/* llm: the real provider, over HTTP, answering through the same hook. */

#include "core/chat.h"
#include "core/kernel.h"
#include "infra/config.h"
#include "infra/session.h"
#include "infra/worker.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static void llm_send(cui_ctx *ui, loom_ctx *c, void *event) {
    (void)event;
    if (!loom_llm_key()[0]) return;              /* offline: the scripted one answers */
    loom_llm_start(c->k, cui_time(ui));
}

static void llm_generate(cui_ctx *ui, loom_ctx *c, void *event) {
    (void)ui;
    (void)c;
    loom_reply *out = event;
    if (!loom_llm_key()[0]) return;
    loom_lock();
    loom_net_state state = g_engine.state;
    if (state == LOOM_NET_IDLE) { loom_unlock(); return; }
    /* Copy what is complete: a stream can hand over half a character, and half
     * a character at the end of the answer draws as a replacement mark for one
     * frame. The rest of it arrives with the next piece. */
    int tn = loom_utf8_complete_len(g_engine.text, g_engine.text_len);
    if (tn > (int)sizeof g_view_text - 1) tn = (int)sizeof g_view_text - 1;
    memcpy(g_view_text, g_engine.text, (size_t)tn);
    g_view_text[tn] = 0;
    int rn = loom_utf8_complete_len(g_engine.reasoning, g_engine.reasoning_len);
    if (rn > (int)sizeof g_view_reason - 1) rn = (int)sizeof g_view_reason - 1;
    memcpy(g_view_reason, g_engine.reasoning, (size_t)rn);
    g_view_reason[rn] = 0;
    out->prompt_tokens = g_engine.prompt_tokens;
    out->completion_tokens = g_engine.completion_tokens;
    out->tool_count = g_engine.tool_count < LOOM_MAX_TOOL_EVENTS ? g_engine.tool_count : LOOM_MAX_TOOL_EVENTS;
    memcpy(g_view_tools, g_engine.tools, sizeof g_view_tools);
    out->tools = g_view_tools;
    snprintf(out->error_buf, sizeof out->error_buf, "%s", g_engine.error);
    out->streaming = g_engine.busy;
    out->stopped = state == LOOM_NET_STOPPED;
    out->failed = state == LOOM_NET_FAILED;
    out->turn_count = g_engine.turn_count;
    memcpy(out->turns, g_engine.turns, sizeof out->turns);
    loom_unlock();
    out->error = out->error_buf;
    out->answer = g_view_text;
    out->reasoning = g_view_reason;
    out->live_text = true;
    out->source_count = loom_collect_links(g_view_text, g_view_sources, 3);
    out->sources = g_view_sources;
    out->think_at = out->tool_at = out->tool_done_at = out->answer_at = out->cite_at = 0.0f;
    out->total = 0.0f;
}

static void llm_apply(loom_ctx *c) {
    loom_add_hook(c, LOOM_HOOK_SEND, llm_send);
    loom_add_hook(c, LOOM_HOOK_GENERATE, llm_generate);
    loom_add_tool(c, "calculator", "Evaluate an arithmetic expression and return the result.",
                  "{\"type\":\"object\",\"properties\":{\"expression\":{\"type\":\"string\","
                  "\"description\":\"for example (4210 / 10000) * 100\"}},\"required\":[\"expression\"]}");
    loom_add_tool(c, "clock", "The current local date and time on this machine.", "");
}

const loom_plugin loom_plugin_llm = {
    .id = "llm", .inject = "events tools prompt", .provides = "responder",
    .description = "The real model: streams a chat completion over HTTP and runs the tools it asks for.",
    .prompt = "You have two tools: calculator and clock. Use them instead of guessing.",
    .apply = llm_apply,
};
