/* stream: one request on the wire, and the objects in the answer. */

#include "infra/json.h"
#include "infra/platform.h"
#include "infra/session.h"
#include "infra/stream.h"

#ifdef _WIN32
#include <winhttp.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

loom_sb loom_job_sb(loom_job *j) {
    loom_sb b = { j->messages, j->messages_len, (int)sizeof j->messages };
    return b;
}

void loom_job_flush(loom_job *j, loom_sb *b) {
    j->messages_len = b->len < (int)sizeof j->messages ? b->len : (int)sizeof j->messages - 1;
    j->messages[j->messages_len] = 0;
}

void loom_job_message(loom_job *j, const char *role, const char *text) {
    loom_sb b = loom_job_sb(j);
    if (j->messages_len) loom_sb_raw(&b, ",", 1);
    loom_sb_puts(&b, "{\"role\":");
    loom_sb_json(&b, role);
    loom_sb_puts(&b, ",\"content\":");
    loom_sb_json(&b, text);
    loom_sb_puts(&b, "}");
    loom_job_flush(j, &b);
}

/* ---- reading the stream ---- */

static void loom_sse_calls(loom_job *job, const char *arr) {
    const char *p = loom_j_first(arr);
    while (p) {
        const char *iv = loom_j_field(p, "index");
        int i = iv ? atoi(iv) : job->call_count;
        if (i < 0 || i >= LOOM_MAX_CALLS) return;
        if (i >= job->call_count) job->call_count = i + 1;
        const char *id = loom_j_field(p, "id");
        if (id && *id == '"') loom_j_string(id, job->calls[i].id, sizeof job->calls[i].id);
        const char *fn = loom_j_field(p, "function");
        if (fn) {
            const char *name = loom_j_field(fn, "name");
            if (name && *name == '"') loom_j_string(name, job->calls[i].name, sizeof job->calls[i].name);
            const char *a = loom_j_field(fn, "arguments");
            if (a && *a == '"') {
                char frag[600];
                loom_j_string(a, frag, sizeof frag);
                int have = (int)strlen(job->calls[i].args);
                if (have < (int)sizeof job->calls[i].args - 1)
                    snprintf(job->calls[i].args + have, sizeof job->calls[i].args - (size_t)have, "%s", frag);
            }
        }
        p = loom_j_ws(loom_j_skip(p));
        if (*p != ',') break;
        p = loom_j_ws(p + 1);
    }
}

/* One `data: {...}` object from the stream. */
static void loom_sse_chunk(loom_job *job, const char *raw) {
    const char *err = loom_j_field(raw, "error");
    if (err) {
        char msg[280];
        loom_j_string(loom_j_field(err, "message"), msg, sizeof msg);
        loom_lock();
        snprintf(g_engine.error, sizeof g_engine.error, "%s", msg[0] ? msg : "the provider returned an error");
        loom_unlock();
        job->done = true;
        return;
    }
    const char *usage = loom_j_field(raw, "usage");
    if (usage) {
        const char *pt = loom_j_field(usage, "prompt_tokens");
        const char *ct = loom_j_field(usage, "completion_tokens");
        loom_lock();
        if (pt) g_engine.prompt_tokens = atoi(pt);
        if (ct) g_engine.completion_tokens = atoi(ct);
        loom_unlock();
    }
    const char *choice = loom_j_first(loom_j_field(raw, "choices"));
    if (!choice) return;
    const char *msg = loom_j_field(choice, "message");   /* non streaming */
    const char *delta = loom_j_field(choice, "delta");
    if (!delta && msg) delta = msg;
    if (delta) {
        const char *reason = loom_j_field(delta, "reasoning_content");
        if (reason && *reason == '"') {
            char tmp[4096];
            loom_j_string(reason, tmp, sizeof tmp);
            loom_lock();
            loom_append(g_engine.reasoning, (int)sizeof g_engine.reasoning, &g_engine.reasoning_len, tmp);
            loom_unlock();
        }
        const char *content = loom_j_field(delta, "content");
        if (content && *content == '"') {
            char tmp[4096];
            loom_j_string(content, tmp, sizeof tmp);
            loom_lock();
            loom_append(g_engine.text, (int)sizeof g_engine.text, &g_engine.text_len, tmp);
            if (g_engine.state == LOOM_NET_REQUEST) g_engine.state = LOOM_NET_STREAM;
            loom_unlock();
        }
        const char *tc = loom_j_field(delta, "tool_calls");
        if (tc && *tc == '[') loom_sse_calls(job, tc);
    }
    const char *finish = loom_j_field(choice, "finish_reason");
    if (finish && *finish == '"') {
        char why[32];
        loom_j_string(finish, why, sizeof why);
        if (strcmp(why, "tool_calls") == 0) job->tool_requested = true;
    }
    if (job->call_count > 0) job->tool_requested = true;
}

void loom_set_error(const char *msg) {
    loom_lock();
    snprintf(g_engine.error, sizeof g_engine.error, "%s", msg);
    g_engine.state = LOOM_NET_FAILED;
    loom_unlock();
}

/* ---- the POST, and the read loop ---- */

#ifdef _WIN32
static const wchar_t *loom_widen(const char *s, wchar_t *out, int cap) {
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap);
    out[cap - 1] = 0;
    return out;
}

/* A WinHTTP error number on its own says nothing to the person reading it, so
 * the ones that actually happen get a sentence that names the cause. */
static const char *loom_net_reason(DWORD code) {
    switch (code) {
    case 12029: return "nothing accepted the connection";
    case 12007: return "that host name does not resolve";
    case 12002: return "it timed out";
    case 12175: case 12169: return "the TLS handshake failed, often a proxy or a self signed certificate";
    case 12006: return "the connection was closed";
    default: return "the connection failed";
    }
}

bool loom_http(loom_job *job, const char *body, int body_len) {
    wchar_t wurl[512], host[256], path[512], hdr[1600], wkey[400];
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)(sizeof host / sizeof host[0]);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = (DWORD)(sizeof path / sizeof path[0]);
    if (!WinHttpCrackUrl(loom_widen(job->cfg.base_url, wurl, 512), 0, 0, &uc)) {
        loom_set_error("The base URL is not a URL this app can read.");
        return false;
    }
    char host_utf8[256];
    WideCharToMultiByte(CP_UTF8, 0, host, -1, host_utf8, sizeof host_utf8, NULL, NULL);
    host_utf8[sizeof host_utf8 - 1] = 0;
    bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    /* The configured URL is the API root, the way every client spells it;
     * the completions endpoint hangs off it. */
    wchar_t full[600];
    size_t n = wcslen(path);
    while (n > 0 && path[n - 1] == L'/') n--;
    swprintf(full, 600, L"%.*s/chat/completions", (int)n, path);
    swprintf(hdr, 1600, L"Content-Type: application/json\r\nAuthorization: Bearer %s\r\nAccept: text/event-stream\r\n",
             loom_widen(job->key, wkey, 400));
    HINTERNET ses = WinHttpOpen(L"Loom/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { loom_set_error("The HTTP session could not start."); return false; }
    WinHttpSetTimeouts(ses, 15000, 15000, 60000, 120000);
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"POST", full, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             secure ? WINHTTP_FLAG_SECURE : 0)
                        : NULL;
    bool ok = false;
    if (!req) {
        char msg[320];
        snprintf(msg, sizeof msg, "Could not reach %s: %s.", host_utf8, loom_net_reason(GetLastError()));
        loom_set_error(msg);
        goto done;
    }
    if (!WinHttpSendRequest(req, hdr, (DWORD)-1L, (LPVOID)body, (DWORD)body_len, (DWORD)body_len, 0) ||
        !WinHttpReceiveResponse(req, NULL)) {
        char msg[320];
        snprintf(msg, sizeof msg, "Could not reach %s: %s (WinHTTP %lu).", host_utf8, loom_net_reason(GetLastError()),
                 (unsigned long)GetLastError());
        loom_set_error(msg);
        goto done;
    }
    {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        char raw[16384];
        int raw_len = 0;
        bool saw_data = false;
        char line[8192];
        int line_len = 0;
        for (;;) {
            if (g_engine.cancel) break;
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
            char buf[2048];
            DWORD got = 0;
            DWORD want = avail > sizeof buf ? (DWORD)sizeof buf : avail;
            if (!WinHttpReadData(req, buf, want, &got) || got == 0) break;
            for (DWORD i = 0; i < got; i++) {
                char ch = buf[i];
                if (raw_len < (int)sizeof raw - 1) { raw[raw_len++] = ch; raw[raw_len] = 0; }
                if (ch == '\n') {
                    line[line_len] = 0;
                    if (line_len > 5 && memcmp(line, "data:", 5) == 0) {
                        const char *d = line + 5;
                        while (*d == ' ') d++;
                        saw_data = true;
                        if (memcmp(d, "[DONE]", 6) == 0) job->done = true;
                        else loom_sse_chunk(job, d);
                    }
                    line_len = 0;
                    if (job->done) break;
                } else if (ch != '\r' && line_len < (int)sizeof line - 1) {
                    line[line_len++] = ch;
                }
            }
            if (job->done) break;
        }
        if (status >= 400) {
            char msg[300], why[240];
            const char *err = loom_j_field(raw, "error");
            why[0] = 0;
            if (err) loom_j_string(loom_j_field(err, "message"), why, sizeof why);
            if (!why[0]) {
                /* No error object: the first line of the body is all there is,
                 * and a gateway's HTML is still better than nothing. */
                int k = 0;
                for (const char *p = loom_j_ws(raw); *p && k < (int)sizeof why - 1 && *p != '\n'; p++)
                    why[k++] = (*p == '\r' || *p == '<' || *p == '>') ? ' ' : *p;
                why[k] = 0;
            }
            snprintf(msg, sizeof msg, "The provider said HTTP %lu: %s", (unsigned long)status,
                     why[0] ? why : "no message");
            loom_set_error(msg);
            goto done;
        }
        if (!saw_data && raw_len > 0) {
            /* not a stream: the whole body is the one and only chunk */
            const char *err = loom_j_field(raw, "error");
            if (err) {
                char why[240], msg[280];
                loom_j_string(loom_j_field(err, "message"), why, sizeof why);
                snprintf(msg, sizeof msg, "The provider returned an error: %s", why[0] ? why : "no message");
                loom_set_error(msg);
                goto done;
            }
            const char *jbody = strchr(raw, '{');
            if (jbody) loom_sse_chunk(job, jbody);
        }
        ok = true;
    }
done:
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return ok;
}
#else
static bool loom_http(loom_job *job, const char *body, int body_len) {
    (void)job;
    (void)body;
    (void)body_len;
    loom_set_error("This example talks to a provider with WinHTTP, so the real "
                   "model is Windows only; the scripted one answers anywhere.");
    return false;
}
#endif
