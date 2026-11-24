/* The tools, implemented: the calculator the model asks for, and the error a
 * name nobody registered answers with. */

#include "infra/json.h"
#include "infra/tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct loom_calc { const char *p; bool ok; } loom_calc;

static double loom_calc_expr(loom_calc *c);

static double loom_calc_atom(loom_calc *c) {
    c->p = loom_j_ws(c->p);
    if (*c->p == '(') {
        c->p++;
        double v = loom_calc_expr(c);
        c->p = loom_j_ws(c->p);
        if (*c->p == ')') c->p++;
        return v;
    }
    if (*c->p == '-') { c->p++; return -loom_calc_atom(c); }
    if (*c->p == '+') { c->p++; return loom_calc_atom(c); }
    char *end = NULL;
    double v = strtod(c->p, &end);
    if (!end || end == c->p) { c->ok = false; return 0; }
    c->p = end;
    return v;
}

static double loom_calc_term(loom_calc *c) {
    double v = loom_calc_atom(c);
    for (;;) {
        c->p = loom_j_ws(c->p);
        char op = *c->p;
        if (op != '*' && op != '/' && op != '%') return v;
        c->p++;
        double r = loom_calc_atom(c);
        if (op == '*') v *= r;
        else if (r == 0) { c->ok = false; return 0; }
        else v = op == '/' ? v / r : (double)((long long)v % (long long)r);
    }
}

static double loom_calc_expr(loom_calc *c) {
    double v = loom_calc_term(c);
    for (;;) {
        c->p = loom_j_ws(c->p);
        char op = *c->p;
        if (op != '+' && op != '-') return v;
        c->p++;
        double r = loom_calc_term(c);
        v = op == '+' ? v + r : v - r;
    }
}

/* Runs one tool call the model asked for. The two tools here are local on
 * purpose: an answer that needs arithmetic or the clock gets a real result
 * instead of a plausible one. */
void loom_run_tool(const char *name, const char *args, char *out, int cap) {
    if (strcmp(name, "calculator") == 0) {
        const char *e = loom_j_field(args, "expression");
        char expr[200];
        loom_j_string(e, expr, sizeof expr);
        loom_calc c = { expr, true };
        double v = loom_calc_expr(&c);
        if (!c.ok) snprintf(out, (size_t)cap, "{\"error\":\"that is not an expression\"}");
        else snprintf(out, (size_t)cap, "{\"expression\":\"%s\",\"result\":%g}", expr, v);
    } else if (strcmp(name, "clock") == 0) {
        time_t now = time(NULL);
        struct tm tmv;
#ifdef _WIN32
        localtime_s(&tmv, &now);
#else
        tmv = *localtime(&now);
#endif
        snprintf(out, (size_t)cap, "{\"local_time\":\"%04d-%02d-%02d %02d:%02d:%02d\"}",
                 tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    } else {
        /* Saying which tools exist is what a model can act on; a bare refusal
         * just makes it try the same name again. */
        snprintf(out, (size_t)cap,
                 "{\"error\":\"no tool called %s in this window\",\"available\":[\"calculator\",\"clock\"]}", name);
    }
}
