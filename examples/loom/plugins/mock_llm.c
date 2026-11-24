/* mock-llm: the responder, behind the generate hook. */

#include "core/chat.h"
#include "core/content.h"
#include "core/kernel.h"
#include "infra/config.h"

typedef struct mock_llm_state {
    int sends;                     /* how many questions it has answered */
} mock_llm_state;

LOOM_STATE_FITS(mock_llm_state);

static void mock_llm_generate(cui_ctx *ui, loom_ctx *c, void *event) {
    (void)ui;
    (void)c;
    loom_reply *out = event;
    /* With a key configured the real provider answers, so this one steps aside.
     * That is the same seam a second provider would use. */
    if (loom_llm_key()[0]) return;
    out->answer = loom_answer_text;
    out->sources = loom_sources;
    out->source_count = 3;
    out->think_at = 2.6f;
    out->tool_at = 1.2f;
    out->tool_done_at = 3.6f;
    out->answer_at = 3.6f;
    out->cite_at = 6.5f;
    out->total = 7.5f;
}

static void mock_llm_send(cui_ctx *ui, loom_ctx *c, void *event) {
    (void)ui; (void)event;
    mock_llm_state *st = c->state;
    st->sends++;
}

static void mock_llm_apply(loom_ctx *c) {
    loom_add_hook(c, LOOM_HOOK_GENERATE, mock_llm_generate);
    loom_add_hook(c, LOOM_HOOK_SEND, mock_llm_send);
    /* These two belong to the scripted answer, which draws a tool card that
     * says it searched: the worker can run neither of them. So they are
     * contributed only while this plugin is the responder. With a key set the
     * real model answers, and handing it a name that can only be refused is
     * worse than handing it nothing. */
    if (loom_llm_key()[0]) return;
    loom_add_tool(c, "web_search", "Search the web and read the top results.", "");
    loom_add_tool(c, "read_file", "Read a file the user attached.", "");
}

const loom_plugin loom_plugin_mock_llm = {
    .id = "mock-llm", .inject = "events tools prompt", .provides = "responder",
    .description = "The scripted responder: fills the reply through the generate hook, and only when no API key is set.",
    .prompt = "Answer in two short paragraphs and cite the sources you used.",
    .state_size = (int)sizeof(mock_llm_state),
    .apply = mock_llm_apply,
};
