/* the worker: request, then every tool round, then done. */

#include "core/content.h"
#include "core/kernel.h"
#include "infra/config.h"
#include "infra/json.h"
#include "infra/platform.h"
#include "infra/session.h"
#include "infra/stream.h"
#include "infra/tools.h"
#include "infra/worker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
DWORD WINAPI loom_worker(LPVOID param) {
    loom_job *job = param;
    for (int round = 0; round < 4 && !g_engine.cancel; round++) {
        job->done = false;
        job->tool_requested = false;
        job->call_count = 0;
        memset(job->calls, 0, sizeof job->calls);
        /* After a tool round the state has to go back to "waiting", or the
         * window would keep saying a tool is running while the answer streams.
         * Text the model wrote before asking for the tool stays, after a break. */
        loom_lock();
        if (round > 0 && g_engine.text_len > 0)
            loom_append(g_engine.text, (int)sizeof g_engine.text, &g_engine.text_len, "\n\n");
        g_engine.state = LOOM_NET_REQUEST;
        loom_unlock();
        static char body[36864];
        loom_sb b = { body, 0, (int)sizeof body };
        loom_sb_puts(&b, "{\"model\":");
        loom_sb_json(&b, job->cfg.model);
        loom_sb_printf(&b, ",\"stream\":%s", job->cfg.stream ? "true" : "false");
        /* Without this the provider sends no usage while streaming, and the
         * context meter would have nothing real to show. */
        if (job->cfg.stream) loom_sb_puts(&b, ",\"stream_options\":{\"include_usage\":true}");
        loom_sb_printf(&b, ",\"temperature\":%.2f,\"max_tokens\":%d", (double)job->cfg.temperature, job->cfg.max_tokens);
        loom_sb_puts(&b, ",\"messages\":[");
        loom_sb_raw(&b, job->messages, job->messages_len);
        loom_sb_puts(&b, "]");
        if (job->tools[0]) {
            loom_sb_puts(&b, ",\"tools\":[");
            loom_sb_puts(&b, job->tools);
            loom_sb_puts(&b, "]");
        }
        loom_sb_puts(&b, "}");
        if (!loom_http(job, body, b.len)) break;
        if (g_engine.cancel) break;
        if (job->call_count == 0 || !job->tool_requested) break;
        /* The model asked for a tool: run it, tell it the result, ask again. */
        loom_lock();
        g_engine.state = LOOM_NET_TOOL;
        char answer[LOOM_TEXT_CAP];
        snprintf(answer, sizeof answer, "%s", g_engine.text);
        loom_unlock();
        loom_sb m = loom_job_sb(job);
        loom_sb_puts(&m, ",{\"role\":\"assistant\",\"content\":");
        loom_sb_json(&m, answer);
        loom_sb_puts(&m, ",\"tool_calls\":[");
        for (int i = 0; i < job->call_count; i++) {
            if (i) loom_sb_raw(&m, ",", 1);
            loom_sb_puts(&m, "{\"id\":");
            loom_sb_json(&m, job->calls[i].id[0] ? job->calls[i].id : "call_0");
            loom_sb_puts(&m, ",\"type\":\"function\",\"function\":{\"name\":");
            loom_sb_json(&m, job->calls[i].name);
            loom_sb_puts(&m, ",\"arguments\":");
            loom_sb_json(&m, job->calls[i].args[0] ? job->calls[i].args : "{}");
            loom_sb_puts(&m, "}}");
        }
        loom_sb_puts(&m, "]}");
        for (int i = 0; i < job->call_count; i++) {
            char result[512];
            LARGE_INTEGER t0, t1, freq;
            QueryPerformanceCounter(&t0);
            QueryPerformanceFrequency(&freq);
            loom_run_tool(job->calls[i].name, job->calls[i].args, result, sizeof result);
            QueryPerformanceCounter(&t1);
            float secs = (float)((double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart);
            /* A tool that answered with an error is marked as one, so the card
             * cannot show a green tick over a refusal. */
            bool bad = strncmp(loom_j_ws(result), "{\"error\"", 8) == 0;
            loom_tool_event_add(job->calls[i].name, job->calls[i].args, result, secs, false, bad);
            loom_sb_puts(&m, ",{\"role\":\"tool\",\"tool_call_id\":");
            loom_sb_json(&m, job->calls[i].id[0] ? job->calls[i].id : "call_0");
            loom_sb_puts(&m, ",\"content\":");
            loom_sb_json(&m, result);
            loom_sb_puts(&m, "}");
        }
        loom_job_flush(job, &m);
    }
    loom_lock();
    if (g_engine.cancel) g_engine.state = LOOM_NET_STOPPED;
    else if (g_engine.state != LOOM_NET_FAILED) g_engine.state = LOOM_NET_DONE;
    g_engine.busy = false;
    g_engine.ended = 0;
    loom_unlock();
    free(job);
    return 0;
}
#endif

/* Builds the request from the conversation and starts the worker. */
bool loom_llm_start(loom_kernel *k, double now) {
    const char *key = loom_llm_key();
    if (!key[0] || g_engine.busy) return false;
    loom_job *job = (loom_job *)calloc(1, sizeof *job);
    if (!job) return false;
    job->cfg = g_llm;
    snprintf(job->key, sizeof job->key, "%s", key);
    /* The system prompt is what the plugins declared, then the user's line. */
    char sys[4096];
    loom_sb sb = { sys, 0, (int)sizeof sys };
    for (int i = 0; i < k->prompt_count; i++) {
        loom_sb_puts(&sb, k->prompts[i].text);
        loom_sb_raw(&sb, "\n", 1);
    }
    loom_sb_puts(&sb, g_llm.extra_system);
    loom_job_message(job, "system", sys);
    /* The transcript is the conversation: the turn already on screen, then
     * every turn since, with the question that is being asked now last. */
    loom_lock();
    if (k->app->reask && g_engine.turn_count > 0 && g_engine.turns[g_engine.turn_count - 1].mine) {
        g_engine.turn_count--;                 /* the same question, asked again */
    } else if (g_engine.state != LOOM_NET_IDLE && g_engine.text_len > 0) {
        loom_turn_push(false, g_engine.text);  /* the last answer becomes history */
    }
    k->app->reask = false;
    loom_turn_push(true, k->app->asked);
    loom_turn turns[LOOM_MAX_TURNS];
    int turn_count = g_engine.turn_count;
    memcpy(turns, g_engine.turns, sizeof turns);
    loom_unlock();
    loom_job_message(job, "user", "Why do immediate mode toolkits feel so fast? Cite a few sources.");
    loom_job_message(job, "assistant", loom_answer_text);
    for (int i = 0; i < turn_count; i++)
        loom_job_message(job, turns[i].mine ? "user" : "assistant", turns[i].text);
    {
        loom_sb tb = { job->tools, 0, (int)sizeof job->tools };
        for (int i = 0; i < k->tool_count; i++) {
            if (i) loom_sb_raw(&tb, ",", 1);
            loom_sb_puts(&tb, "{\"type\":\"function\",\"function\":{\"name\":");
            loom_sb_json(&tb, k->tools[i].name);
            loom_sb_puts(&tb, ",\"description\":");
            loom_sb_json(&tb, k->tools[i].description);
            loom_sb_puts(&tb, ",\"parameters\":");
            loom_sb_puts(&tb, k->tools[i].params[0] ? k->tools[i].params : "{\"type\":\"object\",\"properties\":{}}");
            loom_sb_puts(&tb, "}}");
        }
    }
    loom_lock();
    g_engine.state = LOOM_NET_REQUEST;
    g_engine.busy = true;
    g_engine.cancel = false;
    g_engine.text_len = 0;
    g_engine.text[0] = 0;
    g_engine.reasoning_len = 0;
    g_engine.reasoning[0] = 0;
    g_engine.error[0] = 0;
    g_engine.tool_count = 0;
    g_engine.prompt_tokens = g_engine.completion_tokens = 0;
    g_engine.started = now;
    loom_unlock();
#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, loom_worker, job, 0, NULL);
    if (!th) {
        free(job);
        loom_set_error("The request thread could not start.");
        loom_lock();
        g_engine.busy = false;
        loom_unlock();
        return false;
    }
    CloseHandle(th);
    return true;
#else
    free(job);
    loom_lock();
    g_engine.busy = false;
    loom_unlock();
    loom_set_error("This example talks to a provider with WinHTTP, so the real model is Windows only.");
    return false;
#endif
}

void loom_llm_cancel(void) {
    loom_lock();
    if (g_engine.busy) g_engine.cancel = true;
    loom_unlock();
}
