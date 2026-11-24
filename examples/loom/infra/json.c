/* json: enough to read a streamed completion, and to write a config file. */

/* A full parser would be more code than the example. This walks objects by
 * name and decodes strings properly, including \u escapes and surrogate
 * pairs, which is what a Chinese answer needs. */

#include "infra/json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *loom_j_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static const char *loom_j_past_string(const char *p) {
    p++;
    while (*p) {
        if (*p == '\\' && p[1]) p += 2;
        else if (*p == '"') return p + 1;
        else p++;
    }
    return p;
}

static void loom_utf8_put(char *out, int cap, int *len, unsigned cp) {
    int n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (*len + n >= cap) return;
    if (n == 1) out[(*len)++] = (char)cp;
    else if (n == 2) {
        out[(*len)++] = (char)(0xC0 | (cp >> 6));
        out[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else if (n == 3) {
        out[(*len)++] = (char)(0xE0 | (cp >> 12));
        out[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*len)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        out[(*len)++] = (char)(0xF0 | (cp >> 18));
        out[(*len)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*len)++] = (char)(0x80 | (cp & 0x3F));
    }
}

static unsigned loom_hex4(const char *p) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char h = p[i];
        if (!h) return v;
        v = v * 16 + (unsigned)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
    }
    return v;
}

/* Reads the string at p (which points at the opening quote) into out. */
const char *loom_j_string(const char *p, char *out, int cap) {
    int n = 0;
    if (out && cap) out[0] = 0;
    if (!p || *p != '"') return p;
    p++;
    while (*p && *p != '"') {
        unsigned c = (unsigned char)*p;
        if (c == '\\' && p[1]) {
            p++;
            char e = *p;
            if (e == 'n') { c = '\n'; p++; }
            else if (e == 't') { c = '\t'; p++; }
            else if (e == 'r') { c = '\r'; p++; }
            else if (e == 'b') { c = '\b'; p++; }
            else if (e == 'f') { c = '\f'; p++; }
            else if (e == 'u') {
                unsigned cp = loom_hex4(p + 1);
                p += 5;
                if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = loom_hex4(p + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                loom_utf8_put(out, cap, &n, cp);
                continue;
            } else { c = (unsigned char)e; p++; }
        } else p++;
        if (n + 1 < cap) out[n++] = (char)c;
    }
    if (out && cap) out[n] = 0;
    return *p == '"' ? p + 1 : p;
}

const char *loom_j_skip(const char *p) {
    p = loom_j_ws(p);
    if (*p == '"') return loom_j_past_string(p);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') { p = loom_j_past_string(p); continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                if (--depth == 0) return p + 1;
            }
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

/* The value of a key in the object at obj, or NULL. */
const char *loom_j_field(const char *obj, const char *key) {
    if (!obj) return NULL;
    const char *p = loom_j_ws(obj);
    if (*p != '{') return NULL;
    p++;
    for (;;) {
        char name[48];
        p = loom_j_ws(p);
        if (*p != '"') return NULL;
        p = loom_j_string(p, name, sizeof name);
        p = loom_j_ws(p);
        if (*p != ':') return NULL;
        p = loom_j_ws(p + 1);
        if (strcmp(name, key) == 0) return p;
        p = loom_j_ws(loom_j_skip(p));
        if (*p != ',') return NULL;
        p++;
    }
}

const char *loom_j_first(const char *arr) {
    if (!arr) return NULL;
    arr = loom_j_ws(arr);
    if (*arr != '[') return NULL;
    arr = loom_j_ws(arr + 1);
    return *arr == ']' ? NULL : arr;
}

/* A small string builder: a buffer, a length and a capacity. */
void loom_sb_raw(loom_sb *b, const char *s, int n) {
    if (n < 0) n = (int)strlen(s);
    if (b->p && b->len + n < b->cap) memcpy(b->p + b->len, s, (size_t)n);
    b->len += n;
    if (b->p && b->cap > 0) b->p[b->len < b->cap ? b->len : b->cap - 1] = 0;
}

void loom_sb_puts(loom_sb *b, const char *s) { loom_sb_raw(b, s, -1); }

void loom_sb_printf(loom_sb *b, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) loom_sb_raw(b, tmp, n >= (int)sizeof tmp ? (int)sizeof tmp - 1 : n);
}

/* A JSON string literal: quotes and escapes included. */
void loom_sb_json(loom_sb *b, const char *s) {
    loom_sb_raw(b, "\"", 1);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { char e[2] = { '\\', (char)c }; loom_sb_raw(b, e, 2); }
        else if (c == '\n') loom_sb_raw(b, "\\n", 2);
        else if (c == '\r') loom_sb_raw(b, "\\r", 2);
        else if (c == '\t') loom_sb_raw(b, "\\t", 2);
        else if (c < 0x20) loom_sb_printf(b, "\\u%04x", c);
        else loom_sb_raw(b, (const char *)&c, 1);
    }
    loom_sb_raw(b, "\"", 1);
}
