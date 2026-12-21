/* Geometry: a small plane geometry board in the manner of GeoGebra. Points, segments,
 * lines and circles are objects; a dependent point recomputes from what it was built on,
 * so dragging a free point moves everything that depends on it. The canvas draws axes,
 * a grid and the construction; the panel lists the objects and edits the selection.
 *
 * It is a prototype of the shape such an app takes on CUI, not a full geometry system:
 * there is no algebra input field, no conics, no 3D and no undo yet. */
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define MAX_OBJ 256
#define PI 3.14159265358979
#define UNIT_PX 64.0f                 /* pixels per world unit at 100% zoom */

typedef enum { OBJ_POINT, OBJ_SEGMENT, OBJ_LINE, OBJ_CIRCLE } obj_kind;
/* what a dependent point is: the intersection of two objects */
typedef enum { DEF_FREE, DEF_LINE_LINE, DEF_LINE_CIRCLE, DEF_CIRCLE_CIRCLE } point_def;
typedef enum { TOOL_MOVE, TOOL_POINT, TOOL_SEGMENT, TOOL_LINE, TOOL_CIRCLE, TOOL_INTERSECT } tool;

typedef struct {
    bool alive, visible;
    obj_kind kind;
    char name[10];
    double x, y;                      /* the point's place, or a dependent point's result */
    int a, b;                         /* the objects it is made from: endpoints, centre and rim, or the pair */
    point_def def;
    bool valid;                       /* a dependent point found its intersection this frame */
} geo_obj;

typedef struct {
    geo_obj objs[MAX_OBJ];
    int count;
    int point_seq, line_seq, circle_seq;
    tool tool;
    int selected, hover, drag, pending_point, pending_obj;
    bool mouse_down, panning;
    cui_vec2 pan_mouse;
    double pan_x, pan_y;              /* the world point at the canvas centre */
    float zoom;
    cui_rect rect;                    /* the canvas, as painted last frame */
    char status[160];
} geo;

static void frame(cui_ctx *ui, void *user);

/* --- the plane ----------------------------------------------------------- */

static double scale_of(const geo *g) { return UNIT_PX * (double)g->zoom; }

static cui_vec2 to_screen(const geo *g, double wx, double wy) {
    double s = scale_of(g);
    return (cui_vec2){ (float)(g->rect.x + g->rect.w * 0.5 + (wx - g->pan_x) * s),
                       (float)(g->rect.y + g->rect.h * 0.5 - (wy - g->pan_y) * s) };
}

static void to_world(const geo *g, cui_vec2 p, double *wx, double *wy) {
    double s = scale_of(g);
    *wx = g->pan_x + (p.x - (g->rect.x + g->rect.w * 0.5)) / s;
    *wy = g->pan_y - (p.y - (g->rect.y + g->rect.h * 0.5)) / s;
}

/* a grid step that reads as 1, 2 or 5 times a power of ten */
static double nice_step(double raw) {
    if (!(raw > 0)) return 1;
    double p = pow(10.0, floor(log10(raw)));
    double m = raw / p;
    return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 5 ? 5 : 10) * p;
}

/* --- the objects --------------------------------------------------------- */

static void name_point(geo *g, char *buf, size_t cap) {
    int n = g->point_seq++;
    if (n < 26) snprintf(buf, cap, "%c", 'A' + n);
    else snprintf(buf, cap, "P%d", n + 1);
}

static void name_line(geo *g, char *buf, size_t cap) {
    int n = g->line_seq++;
    if (n < 26) snprintf(buf, cap, "%c", 'a' + n);
    else snprintf(buf, cap, "l%d", n + 1);
}

static void name_circle(geo *g, char *buf, size_t cap) {
    snprintf(buf, cap, "c%d", ++g->circle_seq);
}

static int add_obj(geo *g) {
    if (g->count >= MAX_OBJ) return -1;
    geo_obj *o = &g->objs[g->count];
    memset(o, 0, sizeof *o);
    o->alive = true;
    o->visible = true;
    o->def = DEF_FREE;
    o->valid = true;
    o->a = o->b = -1;
    return g->count++;
}

static int add_point(geo *g, double x, double y) {
    int i = add_obj(g);
    if (i < 0) return -1;
    geo_obj *o = &g->objs[i];
    o->kind = OBJ_POINT;
    o->x = x;
    o->y = y;
    name_point(g, o->name, sizeof o->name);
    return i;
}

static int add_dependent(geo *g, point_def def, int a, int b) {
    int i = add_obj(g);
    if (i < 0) return -1;
    geo_obj *o = &g->objs[i];
    o->kind = OBJ_POINT;
    o->def = def;
    o->a = a;
    o->b = b;
    o->valid = false;
    name_point(g, o->name, sizeof o->name);
    return i;
}

static int add_line_kind(geo *g, obj_kind kind, int a, int b) {
    int i = add_obj(g);
    if (i < 0) return -1;
    geo_obj *o = &g->objs[i];
    o->kind = kind;
    o->a = a;
    o->b = b;
    name_line(g, o->name, sizeof o->name);
    return i;
}

static int add_circle(geo *g, int centre, int rim) {
    int i = add_obj(g);
    if (i < 0) return -1;
    geo_obj *o = &g->objs[i];
    o->kind = OBJ_CIRCLE;
    o->a = centre;
    o->b = rim;
    name_circle(g, o->name, sizeof o->name);
    return i;
}

/* the implicit line through a segment's or a line's two points: a*x + b*y + c = 0 */
static void implicit_of(const geo *g, const geo_obj *o, double *a, double *b, double *c) {
    const geo_obj *p = &g->objs[o->a], *q = &g->objs[o->b];
    *a = p->y - q->y;
    *b = q->x - p->x;
    *c = p->x * q->y - q->x * p->y;
}

static void circle_of(const geo *g, const geo_obj *o, double *cx, double *cy, double *r) {
    const geo_obj *c = &g->objs[o->a], *p = &g->objs[o->b];
    *cx = c->x;
    *cy = c->y;
    *r = hypot(p->x - c->x, p->y - c->y);
}

static double dist2(double ax, double ay, double bx, double by) {
    double dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}

static bool on_segment(const geo *g, const geo_obj *s, double x, double y) {
    const geo_obj *p = &g->objs[s->a], *q = &g->objs[s->b];
    double dx = q->x - p->x, dy = q->y - p->y, len2 = dx * dx + dy * dy;
    if (len2 < 1e-12) return false;
    double t = ((x - p->x) * dx + (y - p->y) * dy) / len2;
    return t >= -1e-9 && t <= 1 + 1e-9;
}

static bool inter_lines(const geo *g, const geo_obj *s, const geo_obj *t, double *x, double *y) {
    double a1, b1, c1, a2, b2, c2;
    implicit_of(g, s, &a1, &b1, &c1);
    implicit_of(g, t, &a2, &b2, &c2);
    double det = a1 * b2 - a2 * b1;
    if (fabs(det) < 1e-12) return false;
    double px = (b1 * c2 - b2 * c1) / det, py = (c1 * a2 - c2 * a1) / det;
    if (s->kind == OBJ_SEGMENT && !on_segment(g, s, px, py)) return false;
    if (t->kind == OBJ_SEGMENT && !on_segment(g, t, px, py)) return false;
    *x = px;
    *y = py;
    return true;
}

/* the first point of a line and a circle that are both on the drawn shapes */
static int inter_line_circle(const geo *g, const geo_obj *l, const geo_obj *c, double *x, double *y) {
    double cx, cy, r;
    circle_of(g, c, &cx, &cy, &r);
    double a, b, k;
    implicit_of(g, l, &a, &b, &k);
    double den = a * a + b * b;
    if (den < 1e-18) return 0;
    double dist = (a * cx + b * cy + k) / sqrt(den);
    if (fabs(dist) > r + 1e-9) return 0;
    double foot_x = cx - a * (a * cx + b * cy + k) / den;
    double foot_y = cy - b * (a * cx + b * cy + k) / den;
    double half = sqrt(fmax(0.0, r * r - dist * dist));
    double ux = -b / sqrt(den), uy = a / sqrt(den);
    double px[2] = { foot_x + half * ux, foot_x - half * ux };
    double py[2] = { foot_y + half * uy, foot_y - half * uy };
    int n = 0;
    for (int i = 0; i < 2 && n < 1; i++)
        if (l->kind != OBJ_SEGMENT || on_segment(g, l, px[i], py[i])) { *x = px[i]; *y = py[i]; n++; }
    return n;
}

static int inter_circles(const geo *g, const geo_obj *p, const geo_obj *q, double *x, double *y) {
    double x1, y1, r1, x2, y2, r2;
    circle_of(g, p, &x1, &y1, &r1);
    circle_of(g, q, &x2, &y2, &r2);
    double dx = x2 - x1, dy = y2 - y1, d = hypot(dx, dy);
    if (d < 1e-12 || d > r1 + r2 + 1e-9 || d < fabs(r1 - r2) - 1e-9) return 0;
    double a = (r1 * r1 - r2 * r2 + d * d) / (2 * d);
    double h = sqrt(fmax(0.0, r1 * r1 - a * a));
    double mx = x1 + a * dx / d, my = y1 + a * dy / d;
    double ux = -dy / d, uy = dx / d;
    *x = mx + h * ux;
    *y = my + h * uy;
    return 1;
}

/* a dependent point is computed from what it was built on, in creation order, so a
 * parent is always up to date before its child is asked. */
static void recompute(geo *g) {
    for (int i = 0; i < g->count; i++) {
        geo_obj *o = &g->objs[i];
        if (!o->alive || o->kind != OBJ_POINT || o->def == DEF_FREE) continue;
        if (o->a < 0 || o->b < 0 || o->a >= g->count || o->b >= g->count ||
            !g->objs[o->a].alive || !g->objs[o->b].alive) { o->valid = false; continue; }
        double x = 0, y = 0;
        int n = 0;
        switch (o->def) {
            case DEF_LINE_LINE: n = inter_lines(g, &g->objs[o->a], &g->objs[o->b], &x, &y) ? 1 : 0; break;
            case DEF_LINE_CIRCLE: n = inter_line_circle(g, &g->objs[o->a], &g->objs[o->b], &x, &y); break;
            case DEF_CIRCLE_CIRCLE: n = inter_circles(g, &g->objs[o->a], &g->objs[o->b], &x, &y); break;
            default: break;
        }
        o->valid = n > 0;
        if (n > 0) { o->x = x; o->y = y; }
    }
}

static bool depends_on(const geo_obj *o, int i) {
    if (o->kind == OBJ_POINT && o->def == DEF_FREE) return false;
    return o->a == i || o->b == i;
}

static void delete_at(geo *g, int i) {
    if (i < 0 || i >= g->count || !g->objs[i].alive) return;
    g->objs[i].alive = false;
    for (int j = 0; j < g->count; j++)
        if (g->objs[j].alive && depends_on(&g->objs[j], i)) delete_at(g, j);
    if (g->selected == i) g->selected = -1;
    if (g->pending_point == i) g->pending_point = -1;
    if (g->pending_obj == i) g->pending_obj = -1;
    if (g->drag == i) g->drag = -1;
}

static double segment_length(const geo *g, const geo_obj *o) {
    const geo_obj *p = &g->objs[o->a], *q = &g->objs[o->b];
    return hypot(q->x - p->x, q->y - p->y);
}

static double circle_radius(const geo *g, const geo_obj *o) {
    const geo_obj *c = &g->objs[o->a], *p = &g->objs[o->b];
    return hypot(p->x - c->x, p->y - c->y);
}

/* the object under the pointer, in screen points; points first, then the shapes */
static int pick(geo *g, cui_vec2 m) {
    for (int i = g->count - 1; i >= 0; i--) {
        geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible || o->kind != OBJ_POINT || !o->valid) continue;
        cui_vec2 p = to_screen(g, o->x, o->y);
        if (hypot(p.x - m.x, p.y - m.y) <= 10) return i;
    }
    for (int i = g->count - 1; i >= 0; i--) {
        geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible || o->kind == OBJ_POINT) continue;
        if (o->kind == OBJ_CIRCLE) {
            cui_vec2 c = to_screen(g, g->objs[o->a].x, g->objs[o->a].y);
            double r = circle_radius(g, o) * scale_of(g);
            if (fabs(hypot(m.x - c.x, m.y - c.y) - r) <= 7) return i;
        } else {
            cui_vec2 p = to_screen(g, g->objs[o->a].x, g->objs[o->a].y);
            cui_vec2 q = to_screen(g, g->objs[o->b].x, g->objs[o->b].y);
            if (o->kind == OBJ_SEGMENT) {
                double dx = q.x - p.x, dy = q.y - p.y, len2 = dx * dx + dy * dy;
                double t = len2 > 1e-9 ? ((m.x - p.x) * dx + (m.y - p.y) * dy) / len2 : 0;
                t = t < 0 ? 0 : t > 1 ? 1 : t;
                if (hypot(m.x - (p.x + t * dx), m.y - (p.y + t * dy)) <= 7) return i;
            } else {
                double a, b, c, den;
                implicit_of(g, o, &a, &b, &c);
                den = a * a + b * b;
                if (den > 1e-18 && fabs(a * m.x + b * m.y + c) / sqrt(den) <= 7) return i;
            }
        }
    }
    return -1;
}

/* --- painting ------------------------------------------------------------ */

static const char *kind_name(obj_kind k) {
    return k == OBJ_POINT ? "Point" : k == OBJ_SEGMENT ? "Segment" : k == OBJ_LINE ? "Line" : "Circle";
}

static void format_value(const geo *g, const geo_obj *o, char *buf, size_t cap) {
    switch (o->kind) {
        case OBJ_POINT:
            if (!o->valid) snprintf(buf, cap, "undefined");
            else snprintf(buf, cap, "(%.2f, %.2f)", o->x, o->y);
            break;
        case OBJ_SEGMENT: snprintf(buf, cap, "%.2f", segment_length(g, o)); break;
        case OBJ_LINE: snprintf(buf, cap, "through %s and %s", g->objs[o->a].name, g->objs[o->b].name); break;
        case OBJ_CIRCLE: snprintf(buf, cap, "r = %.2f", circle_radius(g, o)); break;
    }
}

static void label_at(cui_ctx *ui, cui_vec2 p, const char *text, cui_color color) {
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_BODY, 12, text, -1);
    cui_draw_text(ui, CUI_FONT_BODY, 12, (cui_vec2){ p.x - m.width * 0.5f, p.y - m.height - 6 }, color, text, -1);
}

/* clip an infinite line through p and q to the rectangle; false when it misses */
static bool clip_line(cui_rect r, cui_vec2 p, cui_vec2 q, cui_vec2 *from, cui_vec2 *to) {
    double dx = q.x - p.x, dy = q.y - p.y;
    double t0 = -1e18, t1 = 1e18;
    if (fabs(dx) < 1e-6) {
        if (p.x < r.x || p.x > r.x + r.w) return false;
    } else {
        double a = (r.x - p.x) / dx, b = (r.x + r.w - p.x) / dx;
        if (a > b) { double t = a; a = b; b = t; }
        if (a > t0) t0 = a;
        if (b < t1) t1 = b;
    }
    if (fabs(dy) < 1e-6) {
        if (p.y < r.y || p.y > r.y + r.h) return false;
    } else {
        double a = (r.y - p.y) / dy, b = (r.y + r.h - p.y) / dy;
        if (a > b) { double t = a; a = b; b = t; }
        if (a > t0) t0 = a;
        if (b < t1) t1 = b;
    }
    if (t0 > t1) return false;
    *from = (cui_vec2){ (float)(p.x + t0 * dx), (float)(p.y + t0 * dy) };
    *to = (cui_vec2){ (float)(p.x + t1 * dx), (float)(p.y + t1 * dy) };
    return true;
}

typedef struct {
    geo *g;
    cui_id wheel;                     /* the wheel region's id, made in the build scope */
} geo_canvas;

static void paint_board(cui_ctx *ui, cui_rect r, void *user) {
    geo_canvas *cv = user;
    geo *g = cv->g;
    g->rect = r;
    cui_wheel_region(ui, cv->wheel, r);
    cui_color grid = CUI_COLOR_BORDER_SUBTLE, axis = CUI_COLOR_BORDER_STRONG, muted = CUI_COLOR_TEXT_MUTED;
    cui_draw_rect(ui, r, CUI_CORNERS(0), CUI_COLOR_BACKGROUND);
    cui_push_clip(ui, r);
    if (r.w < 4 || r.h < 4) { cui_pop_clip(ui); return; }

    double s = scale_of(g);
    double x0, y0, x1, y1;
    to_world(g, (cui_vec2){ r.x, r.y }, &x0, &y1);
    to_world(g, (cui_vec2){ r.x + r.w, r.y + r.h }, &x1, &y0);

    /* the grid: a step that leaves at least 70 points between lines */
    double step = nice_step(70.0 / s);
    int guard = 0;
    for (double x = floor(x0 / step) * step; x <= x1 && guard++ < 400; x += step) {
        cui_vec2 p = to_screen(g, x, 0);
        cui_draw_line(ui, (cui_vec2){ p.x, r.y }, (cui_vec2){ p.x, r.y + r.h }, 1, grid);
    }
    for (double y = floor(y0 / step) * step; y <= y1 && guard++ < 800; y += step) {
        cui_vec2 p = to_screen(g, 0, y);
        cui_draw_line(ui, (cui_vec2){ r.x, p.y }, (cui_vec2){ r.x + r.w, p.y }, 1, grid);
    }

    /* the axes, drawn on whenever they are in view */
    cui_vec2 origin = to_screen(g, 0, 0);
    bool axis_x = origin.y >= r.y && origin.y <= r.y + r.h;
    bool axis_y = origin.x >= r.x && origin.x <= r.x + r.w;
    if (axis_x) cui_draw_line(ui, (cui_vec2){ r.x, origin.y }, (cui_vec2){ r.x + r.w, origin.y }, 1.25f, axis);
    if (axis_y) cui_draw_line(ui, (cui_vec2){ origin.x, r.y }, (cui_vec2){ origin.x, r.y + r.h }, 1.25f, axis);
    if (axis_x && axis_y) cui_draw_circle(ui, origin, 2.5f, axis);

    /* the numbers, on the axis when it is in view, else along the edge */
    char num[32];
    int decimals = step >= 1 ? 0 : step >= 0.1 ? 1 : 2;
    double label_y = axis_x ? origin.y + 6 : r.y + r.h - 18;
    guard = 0;
    for (double x = floor(x0 / step) * step; x <= x1 && guard++ < 400; x += step) {
        if (fabs(x) < step * 0.25) continue;
        cui_vec2 p = to_screen(g, x, 0);
        snprintf(num, sizeof num, "%.*f", decimals, x);
        cui_draw_text(ui, CUI_FONT_MONO, 10, (cui_vec2){ p.x + 3, (float)label_y }, muted, num, -1);
    }
    guard = 0;
    for (double y = floor(y0 / step) * step; y <= y1 && guard++ < 800; y += step) {
        if (fabs(y) < step * 0.25) continue;
        cui_vec2 p = to_screen(g, 0, y);
        snprintf(num, sizeof num, "%.*f", decimals, y);
        cui_text_metrics m = cui_measure_text(ui, CUI_FONT_MONO, 10, num, -1);
        float lx = axis_y ? p.x - m.width - 6 : r.x + 6;
        cui_draw_text(ui, CUI_FONT_MONO, 10, (cui_vec2){ lx, p.y + 5 }, muted, num, -1);
    }

    /* the shapes under the points */
    for (int i = 0; i < g->count; i++) {
        geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible || o->kind == OBJ_POINT) continue;
        bool hot = i == g->hover;
        float width = hot ? 3.0f : 1.75f;
        cui_color color = hot ? CUI_COLOR_ACCENT_STRONG : CUI_COLOR_ACCENT;
        if (o->kind == OBJ_SEGMENT || o->kind == OBJ_LINE) {
            cui_vec2 p = to_screen(g, g->objs[o->a].x, g->objs[o->a].y);
            cui_vec2 q = to_screen(g, g->objs[o->b].x, g->objs[o->b].y);
            if (o->kind == OBJ_SEGMENT) {
                cui_draw_line(ui, p, q, width, color);
            } else {
                cui_vec2 from, to;
                if (clip_line(r, p, q, &from, &to)) cui_draw_line(ui, from, to, width, color);
            }
            if (hot) {
                cui_vec2 mid = { (p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f };
                label_at(ui, mid, o->name, CUI_COLOR_ACCENT_STRONG);
            }
        } else if (o->kind == OBJ_CIRCLE) {
            cui_vec2 c = to_screen(g, g->objs[o->a].x, g->objs[o->a].y);
            double rad = circle_radius(g, o) * s;
            if (rad > 0.5 && rad < 20000)
                cui_draw_arc(ui, c, (float)rad, 0, (float)(2 * PI), width, color);
            if (hot)
                label_at(ui, (cui_vec2){ c.x + (float)rad * 0.7071f, c.y - (float)rad * 0.7071f }, o->name,
                         CUI_COLOR_ACCENT_STRONG);
        }
    }

    /* the points, over them */
    for (int i = 0; i < g->count; i++) {
        geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible || o->kind != OBJ_POINT) continue;
        if (!o->valid) continue;
        cui_vec2 p = to_screen(g, o->x, o->y);
        cui_color fill = o->def == DEF_FREE ? CUI_COLOR_ACCENT : CUI_COLOR_INFO;
        if (i == g->hover || i == g->selected) {
            cui_color ring = cui_color_of(ui, CUI_COLOR_ACCENT);
            ring.a = 70;
            cui_draw_arc(ui, p, 9, 0, (float)(2 * PI), 2, ring);
        }
        cui_draw_circle(ui, p, 4.5f, fill);
        cui_draw_arc(ui, p, 4.5f, 0, (float)(2 * PI), 1, CUI_COLOR_SURFACE);
        label_at(ui, p, o->name, CUI_COLOR_TEXT_SECONDARY);
    }

    /* what the current tool is about to make */
    if (g->pending_point >= 0 && g->objs[g->pending_point].alive) {
        geo_obj *o = &g->objs[g->pending_point];
        cui_vec2 p = to_screen(g, o->x, o->y);
        if (g->tool == TOOL_SEGMENT || g->tool == TOOL_LINE) {
            cui_vec2 m = cui_mouse_pos(ui);
            cui_draw_line(ui, p, m, 1.25f, CUI_COLOR_TEXT_MUTED);
        } else if (g->tool == TOOL_CIRCLE) {
            cui_vec2 m = cui_mouse_pos(ui);
            double rad = hypot(m.x - p.x, m.y - p.y);
            cui_draw_arc(ui, p, (float)rad, 0, (float)(2 * PI), 1.25f, CUI_COLOR_TEXT_MUTED);
        }
    }
    cui_pop_clip(ui);
}

/* --- the algebra panel --------------------------------------------------- */

static void panel(cui_ctx *ui, geo *g) {
    int alive = 0;
    for (int i = 0; i < g->count; i++) alive += g->objs[i].alive;
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
        cui_label(ui, "Algebra");
        cui_spacer(ui);
        char count[24];
        snprintf(count, sizeof count, "%d objects", alive);
        cui_text(ui, count, .size = 12, .color = CUI_COLOR_TEXT_MUTED);
    }
    cui_scroll(ui, .id = "algebra", .width = CUI_FILL, .height = CUI_GROW(1), .gap = 2) {
        if (alive == 0) {
            cui_empty_state(ui, "Nothing built yet", .description = "Pick the Point tool and click the board.",
                            .icon = CUI_ICON_PLUS);
        }
        for (int i = 0; i < g->count; i++) {
            geo_obj *o = &g->objs[i];
            if (!o->alive) continue;
            char value[80], row[128];
            format_value(g, o, value, sizeof value);
            if (o->kind == OBJ_LINE || o->kind == OBJ_CIRCLE) snprintf(row, sizeof row, "%s: %s", o->name, value);
            else snprintf(row, sizeof row, "%s = %s", o->name, value);
            cui_push_id_int(ui, i);
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
                cui_checkbox(ui, "##visible", &o->visible);
                if (cui_button(ui, row, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM,
                               .selected = i == g->selected, .width = CUI_FILL))
                    g->selected = i;
            }
            cui_pop_id(ui);
        }
    }
    cui_separator(ui);
    if (g->selected >= 0 && g->selected < g->count && g->objs[g->selected].alive) {
        geo_obj *o = &g->objs[g->selected];
        char value[80];
        bool removed = false;
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
            cui_label(ui, o->name);
            cui_text(ui, kind_name(o->kind), .size = 12, .color = CUI_COLOR_TEXT_MUTED);
            cui_spacer(ui);
            removed = cui_icon_button(ui, CUI_ICON_TRASH_2, .tooltip = "Delete", .variant = CUI_BUTTON_GHOST,
                                      .size = CUI_SIZE_SM);
        }
        if (!removed) {
            format_value(g, o, value, sizeof value);
            cui_text(ui, value, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
            if (o->kind == OBJ_POINT && o->def == DEF_FREE) {
                float fx = (float)o->x, fy = (float)o->y;
                if (cui_scrub(ui, "x", &fx, -1000, 1000, .step = 0.05f, .format = "%.2f")) o->x = fx;
                if (cui_scrub(ui, "y", &fy, -1000, 1000, .step = 0.05f, .format = "%.2f")) o->y = fy;
            } else if (o->kind == OBJ_POINT) {
                cui_text(ui, "Dependent: moves with what it is built on.", .size = 12,
                         .color = CUI_COLOR_TEXT_MUTED);
            }
        } else {
            delete_at(g, g->selected);
        }
    } else {
        cui_text(ui, "Select an object to see it here.", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
    }
}

/* --- interaction --------------------------------------------------------- */

static void reset(geo *g) {
    memset(g->objs, 0, sizeof g->objs);
    g->count = 0;
    g->point_seq = g->line_seq = g->circle_seq = 0;
    g->selected = g->hover = g->drag = g->pending_point = g->pending_obj = -1;
    g->panning = false;
    g->pan_x = 0.3;
    g->pan_y = 0.4;
    g->zoom = 1;
    /* a construction to start from: a segment, a line that crosses a circle in two places,
     * and the first of those crossings, which follows every drag */
    int a = add_point(g, -1.6, -0.9);
    int b = add_point(g, 1.2, 1.4);
    int c = add_point(g, 2.2, -1.6);
    int e = add_point(g, -0.4, 2.6);
    add_line_kind(g, OBJ_SEGMENT, a, b);
    int line = add_line_kind(g, OBJ_LINE, c, e);
    int circ = add_circle(g, a, b);
    add_dependent(g, DEF_LINE_CIRCLE, line, circ);
}

static void zoom_at(geo *g, cui_vec2 m, double factor) {
    double wx, wy;
    to_world(g, m, &wx, &wy);
    g->zoom = (float)fmax(0.15, fmin(12.0, (double)g->zoom * factor));
    double s = scale_of(g);
    g->pan_x = wx - (m.x - (g->rect.x + g->rect.w * 0.5)) / s;
    g->pan_y = wy + (m.y - (g->rect.y + g->rect.h * 0.5)) / s;
}

static void fit(geo *g) {
    double minx = 1e18, miny = 1e18, maxx = -1e18, maxy = -1e18;
    bool any = false;
    for (int i = 0; i < g->count; i++) {
        geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible) continue;
        if (o->kind == OBJ_POINT && o->valid) {
            any = true;
            if (o->x < minx) minx = o->x;
            if (o->x > maxx) maxx = o->x;
            if (o->y < miny) miny = o->y;
            if (o->y > maxy) maxy = o->y;
        } else if (o->kind == OBJ_CIRCLE) {
            double cx, cy, r;
            circle_of(g, o, &cx, &cy, &r);
            any = true;
            if (cx - r < minx) minx = cx - r;
            if (cx + r > maxx) maxx = cx + r;
            if (cy - r < miny) miny = cy - r;
            if (cy + r > maxy) maxy = cy + r;
        }
    }
    if (!any || g->rect.w < 40) { g->pan_x = 0; g->pan_y = 0; g->zoom = 1; return; }
    double w = fmax(maxx - minx, 1.0), h = fmax(maxy - miny, 1.0);
    double s = fmin((g->rect.w - 90) / w, (g->rect.h - 90) / h);
    g->zoom = (float)fmax(0.15, fmin(12.0, s / UNIT_PX));
    g->pan_x = (minx + maxx) * 0.5;
    g->pan_y = (miny + maxy) * 0.5;
}

/* a point to build from: the one under the pointer, or a new free point there */
static int point_at(geo *g, cui_vec2 m) {
    int hit = pick(g, m);
    if (hit >= 0 && g->objs[hit].kind == OBJ_POINT) return hit;
    double wx, wy;
    to_world(g, m, &wx, &wy);
    return add_point(g, wx, wy);
}

/* --- an SVG of the board, for a slide ------------------------------------ */

/* the part of an infinite line through a and b inside a box (Liang-Barsky) */
static bool clip_world(double ax, double ay, double bx, double by,
                       double x0, double y0, double x1, double y1,
                       double *ox, double *oy, double *ex, double *ey) {
    double dx = bx - ax, dy = by - ay;
    double t0 = -1e18, t1 = 1e18;
    if (fabs(dx) < 1e-12) {
        if (ax < x0 || ax > x1) return false;
    } else {
        double a = (x0 - ax) / dx, b = (x1 - ax) / dx;
        if (a > b) { double t = a; a = b; b = t; }
        if (a > t0) t0 = a;
        if (b < t1) t1 = b;
    }
    if (fabs(dy) < 1e-12) {
        if (ay < y0 || ay > y1) return false;
    } else {
        double a = (y0 - ay) / dy, b = (y1 - ay) / dy;
        if (a > b) { double t = a; a = b; b = t; }
        if (a > t0) t0 = a;
        if (b < t1) t1 = b;
    }
    if (t0 > t1) return false;
    *ox = ax + t0 * dx; *oy = ay + t0 * dy;
    *ex = ax + t1 * dx; *ey = ay + t1 * dy;
    return true;
}

/* the box the visible construction fills, padded; false when there is nothing to show */
static bool content_bounds(const geo *g, double *x0, double *y0, double *x1, double *y1) {
    double bx0 = 1e18, by0 = 1e18, bx1 = -1e18, by1 = -1e18;
    bool any = false;
    for (int i = 0; i < g->count; i++) {
        const geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible) continue;
        double minx, miny, maxx, maxy;
        if (o->kind == OBJ_POINT) {
            if (!o->valid) continue;
            minx = maxx = o->x;
            miny = maxy = o->y;
        } else if (o->kind == OBJ_CIRCLE) {
            double cx, cy, r;
            circle_of(g, o, &cx, &cy, &r);
            minx = cx - r; maxx = cx + r;
            miny = cy - r; maxy = cy + r;
        } else {
            const geo_obj *p = &g->objs[o->a], *q = &g->objs[o->b];
            minx = p->x < q->x ? p->x : q->x;
            maxx = p->x > q->x ? p->x : q->x;
            miny = p->y < q->y ? p->y : q->y;
            maxy = p->y > q->y ? p->y : q->y;
        }
        any = true;
        if (minx < bx0) bx0 = minx;
        if (maxx > bx1) bx1 = maxx;
        if (miny < by0) by0 = miny;
        if (maxy > by1) by1 = maxy;
    }
    if (!any) { bx0 = -5; by0 = -4; bx1 = 5; by1 = 4; }
    *x0 = bx0 - 0.6; *y0 = by0 - 0.6; *x1 = bx1 + 0.6; *y1 = by1 + 0.6;
    return any;
}

static bool export_svg(const geo *g, const char *path) {
    double x0, y0, x1, y1;
    content_bounds(g, &x0, &y0, &x1, &y1);
    double w = fmax(x1 - x0, 1), h = fmax(y1 - y0, 1);
    double s = fmin(100.0, fmin(1600.0 / w, 1000.0 / h));
    int W = (int)ceil(w * s), H = (int)ceil(h * s);

    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\">\n", W, H, W, H);
    fprintf(f, "<title>Geometry board</title>\n");
    fprintf(f, "<rect width=\"100%%\" height=\"100%%\" fill=\"#ffffff\"/>\n");
    /* world to svg: y grows down in SVG, up on the board */
    #define SX(x) ((x) - x0) * s
    #define SY(y) ((y1) - (y)) * s
    double step = nice_step(70.0 / s);
    for (double x = ceil(x0 / step) * step; x <= x1; x += step)
        fprintf(f, "<line x1=\"%.2f\" y1=\"0\" x2=\"%.2f\" y2=\"%d\" stroke=\"#eef0f4\" stroke-width=\"1\"/>\n", SX(x), SX(x), H);
    for (double y = ceil(y0 / step) * step; y <= y1; y += step)
        fprintf(f, "<line x1=\"0\" y1=\"%.2f\" x2=\"%d\" y2=\"%.2f\" stroke=\"#eef0f4\" stroke-width=\"1\"/>\n", SY(y), W, SY(y));
    if (0 >= x0 && 0 <= x1)
        fprintf(f, "<line x1=\"%.2f\" y1=\"0\" x2=\"%.2f\" y2=\"%d\" stroke=\"#c9cfd8\" stroke-width=\"1.3\"/>\n", SX(0), SX(0), H);
    if (0 >= y0 && 0 <= y1)
        fprintf(f, "<line x1=\"0\" y1=\"%.2f\" x2=\"%d\" y2=\"%.2f\" stroke=\"#c9cfd8\" stroke-width=\"1.3\"/>\n", SY(0), W, SY(0));
    fprintf(f, "<g fill=\"none\" stroke=\"#2563eb\" stroke-width=\"2\">\n");
    for (int i = 0; i < g->count; i++) {
        const geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible || o->kind == OBJ_POINT) continue;
        if (o->kind == OBJ_CIRCLE) {
            double cx, cy, r;
            circle_of(g, o, &cx, &cy, &r);
            fprintf(f, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"%.2f\"/>\n", SX(cx), SY(cy), r * s);
        } else {
            const geo_obj *p = &g->objs[o->a], *q = &g->objs[o->b];
            double ax = p->x, ay = p->y, bx = q->x, by = q->y;
            if (o->kind == OBJ_LINE && !clip_world(ax, ay, bx, by, x0, y0, x1, y1, &ax, &ay, &bx, &by)) continue;
            fprintf(f, "<line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\"/>\n", SX(ax), SY(ay), SX(bx), SY(by));
        }
    }
    fprintf(f, "</g>\n");
    for (int i = 0; i < g->count; i++) {
        const geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible || o->kind != OBJ_POINT || !o->valid) continue;
        double px = SX(o->x), py = SY(o->y);
        fprintf(f, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"4.5\" fill=\"%s\"/>\n", px, py,
                o->def == DEF_FREE ? "#2563eb" : "#0ea5e9");
        fprintf(f, "<text x=\"%.2f\" y=\"%.2f\" font-family=\"Inter, Helvetica, Arial, sans-serif\" "
                   "font-size=\"12\" fill=\"#4b5563\" text-anchor=\"middle\">%s</text>\n",
                px, py - 9, o->name);
    }
    #undef SX
    #undef SY
    bool ok = !ferror(f);
    if (fclose(f) != 0) ok = false;
    return ok;
}

/* --- the same construction as data, for a script that draws it elsewhere -- */

static bool export_json(const geo *g, const char *path) {
    double x0, y0, x1, y1;
    content_bounds(g, &x0, &y0, &x1, &y1);
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "{\"bounds\": [%.4f, %.4f, %.4f, %.4f],\n \"objects\": [\n", x0, y0, x1, y1);
    bool first = true;
    for (int i = 0; i < g->count; i++) {
        const geo_obj *o = &g->objs[i];
        if (!o->alive || !o->visible) continue;
        if (o->kind == OBJ_POINT && !o->valid) continue;
        double ax = 0, ay = 0, bx = 0, by = 0, cx = 0, cy = 0, r = 0;
        if (o->kind == OBJ_CIRCLE) {
            circle_of(g, o, &cx, &cy, &r);
        } else if (o->kind != OBJ_POINT) {
            const geo_obj *p = &g->objs[o->a], *q = &g->objs[o->b];
            ax = p->x; ay = p->y;
            bx = q->x; by = q->y;
            if (o->kind == OBJ_LINE && !clip_world(ax, ay, bx, by, x0, y0, x1, y1, &ax, &ay, &bx, &by)) continue;
        }
        if (!first) fprintf(f, ",\n");
        first = false;
        if (o->kind == OBJ_POINT)
            fprintf(f, "  {\"type\": \"point\", \"name\": \"%s\", \"x\": %.4f, \"y\": %.4f, \"free\": %s}",
                    o->name, o->x, o->y, o->def == DEF_FREE ? "true" : "false");
        else if (o->kind == OBJ_CIRCLE)
            fprintf(f, "  {\"type\": \"circle\", \"name\": \"%s\", \"cx\": %.4f, \"cy\": %.4f, \"r\": %.4f}",
                    o->name, cx, cy, r);
        else
            fprintf(f, "  {\"type\": \"%s\", \"name\": \"%s\", \"x1\": %.4f, \"y1\": %.4f, \"x2\": %.4f, \"y2\": %.4f}",
                    o->kind == OBJ_SEGMENT ? "segment" : "line", o->name, ax, ay, bx, by);
    }
    fprintf(f, "\n ]}\n");
    bool ok = !ferror(f);
    if (fclose(f) != 0) ok = false;
    return ok;
}

/* --- how much a frame costs ---------------------------------------------- */

static double now_ms(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER c;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return 1000.0 * (double)c.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
#endif
}

static int bench_frames(int frames, bool software, int w, int h) {
    static geo g;
    reset(&g);
    cui_app *app = cui_app_create(&(cui_app_desc){ .title = "Geometry bench", .width = w, .height = h,
                                                   .hidden = true, .continuous = true, .no_vsync = true,
                                                   .renderer = software ? CUI_RENDERER_SOFTWARE : CUI_RENDERER_OPENGL,
                                                   .theme = CUI_THEME_LIGHT, .accent = CUI_ACCENT_BLUE });
    if (!app) { printf("could not create the window\n"); return 1; }
    printf("%dx%d, %s renderer\n", w, h, cui_app_is_software(app) ? "software" : "OpenGL");
    double build_ms = 0, wait_ms = 0;
    int counted = 0;
    for (int n = 0; n < frames; n++) {
        double a = now_ms();
        if (!cui_app_frame(app)) break;
        double b = now_ms();
        frame(cui_app_ui(app), &g);
        double c = now_ms();
        if (n >= 10) {   /* the first frames make the font atlas and the buffers */
            wait_ms += b - a;
            build_ms += c - b;
            counted++;
        }
    }
    if (!counted) { cui_app_destroy(app); return 1; }
    printf("%d frames, %d objects: build %.3f ms per frame, present and wait %.2f ms\n",
           counted, g.count, build_ms / counted, wait_ms / counted);
    /* the repaint itself: render the same UI into a buffer, without the frame cap */
    int cw = (int)cui_app_size(app).x, ch = (int)cui_app_size(app).y;
    unsigned char *px = malloc((size_t)cw * (size_t)ch * 4);
    if (px) {
        double shot = 0;
        int shots = 0;
        for (int i = 0; i < 40; i++) {
            double a = now_ms();
            if (!cui_app_screenshot(app, px, cw, ch)) break;
            shot += now_ms() - a;
            shots++;
        }
        if (shots) printf("%dx%d: %.2f ms per full-window repaint\n", cw, ch, shot / shots);
        free(px);
    }
    cui_app_destroy(app);
    return 0;
}

static void set_status(geo *g) {
    if (g->pending_point >= 0) {
        snprintf(g->status, sizeof g->status, "%s: pick the second point, Esc cancels.",
                 g->tool == TOOL_CIRCLE ? "Circle" : g->tool == TOOL_SEGMENT ? "Segment" : "Line");
    } else if (g->pending_obj >= 0) {
        snprintf(g->status, sizeof g->status, "Intersect: pick the second line or circle, Esc cancels.");
    } else if (g->tool == TOOL_MOVE) {
        snprintf(g->status, sizeof g->status,
                 "Drag a free point to move it, drag the board to pan, wheel to zoom.");
    } else if (g->tool == TOOL_POINT) {
        snprintf(g->status, sizeof g->status, "Point: click the board to place a free point.");
    } else if (g->tool == TOOL_SEGMENT) {
        snprintf(g->status, sizeof g->status, "Segment: pick its first point, or click to make one.");
    } else if (g->tool == TOOL_LINE) {
        snprintf(g->status, sizeof g->status, "Line: pick its first point, or click to make one.");
    } else if (g->tool == TOOL_CIRCLE) {
        snprintf(g->status, sizeof g->status, "Circle: pick the centre, then a point on its rim.");
    } else {
        snprintf(g->status, sizeof g->status, "Intersect: pick a line, segment or circle.");
    }
}

static void handle_board(cui_ctx *ui, geo *g, cui_rect r, cui_id wheel_id) {
    cui_vec2 m = cui_mouse_pos(ui);
    bool inside = m.x >= r.x && m.x <= r.x + r.w && m.y >= r.y && m.y <= r.y + r.h;
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    bool press = down && !g->mouse_down;
    g->hover = inside ? pick(g, m) : -1;

    if (inside) {
        cui_vec2 wheel;
        if (cui_wheel_take(ui, wheel_id, &wheel) && fabsf(wheel.y) > 0.0f)
            zoom_at(g, m, expf(wheel.y * 0.14f));
    }

    if (press && inside) {
        if (g->tool == TOOL_MOVE) {
            int hit = pick(g, m);
            if (hit >= 0) {
                g->selected = hit;
                if (g->objs[hit].kind == OBJ_POINT && g->objs[hit].def == DEF_FREE) g->drag = hit;
            } else {
                g->panning = true;
                g->pan_mouse = m;
            }
        } else if (g->tool == TOOL_POINT) {
            double wx, wy;
            to_world(g, m, &wx, &wy);
            int i = add_point(g, wx, wy);
            if (i >= 0) g->selected = i;
        } else if (g->tool == TOOL_INTERSECT) {
            int hit = pick(g, m);
            if (hit >= 0 && g->objs[hit].kind != OBJ_POINT) {
                if (g->pending_obj < 0) {
                    g->pending_obj = hit;
                } else if (g->pending_obj != hit) {
                    obj_kind ka = g->objs[g->pending_obj].kind, kb = g->objs[hit].kind;
                    point_def def = DEF_LINE_LINE;
                    int a = g->pending_obj, b = hit;
                    if (ka == OBJ_CIRCLE && kb == OBJ_CIRCLE) def = DEF_CIRCLE_CIRCLE;
                    else if (ka == OBJ_CIRCLE) def = DEF_LINE_CIRCLE, a = hit, b = g->pending_obj;
                    else if (kb == OBJ_CIRCLE) def = DEF_LINE_CIRCLE;
                    int p = add_dependent(g, def, a, b);
                    if (p >= 0) g->selected = p;
                    g->pending_obj = -1;
                }
            }
        } else {
            int p = point_at(g, m);
            if (p >= 0) {
                if (g->pending_point < 0) {
                    g->pending_point = p;
                } else if (g->pending_point != p) {
                    int made = g->tool == TOOL_CIRCLE ? add_circle(g, g->pending_point, p)
                               : add_line_kind(g, g->tool == TOOL_SEGMENT ? OBJ_SEGMENT : OBJ_LINE,
                                               g->pending_point, p);
                    if (made >= 0) g->selected = made;
                    g->pending_point = -1;
                }
            }
        }
    }

    if (down && g->drag >= 0 && g->drag < g->count) {
        double wx, wy;
        to_world(g, m, &wx, &wy);
        g->objs[g->drag].x = wx;
        g->objs[g->drag].y = wy;
    }
    if (down && g->panning) {
        double s = scale_of(g);
        g->pan_x -= (m.x - g->pan_mouse.x) / s;
        g->pan_y += (m.y - g->pan_mouse.y) / s;
        g->pan_mouse = m;
    }
    if (!down) {
        g->drag = -1;
        g->panning = false;
    }
    g->mouse_down = down;

    if (!cui_wants_keyboard(ui)) {
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
            g->pending_point = g->pending_obj = -1;
            g->selected = -1;
        }
        if ((cui_key_pressed(ui, CUI_KEY_DELETE) || cui_key_pressed(ui, CUI_KEY_BACKSPACE)) && g->selected >= 0) {
            int i = g->selected;
            delete_at(g, i);
            g->selected = -1;
        }
        if (cui_key_pressed(ui, CUI_KEY_F)) fit(g);
    }
}

/* --- the app ------------------------------------------------------------- */

static void frame(cui_ctx *ui, void *user) {
    geo *g = user;
    recompute(g);
    set_status(g);

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
        cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 10, .gap = 14, .align = CUI_ALIGN_CENTER,
                .bg = CUI_COLOR_SURFACE) {
            cui_heading(ui, "Geometry", 3);
            cui_text(ui, "Points, lines and circles that follow", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
            cui_spacer(ui);
            static const char *const tools[] = { "Move", "Point", "Segment", "Line", "Circle", "Intersect" };
            int tool_index = (int)g->tool;
            if (cui_segmented(ui, "tool", tools, 6, &tool_index, .size = CUI_SIZE_SM)) {
                g->tool = (tool)tool_index;
                g->pending_point = g->pending_obj = -1;
            }
            if (cui_button(ui, "Fit", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_GHOST)) fit(g);
            if (cui_button(ui, "Reset", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_GHOST)) reset(g);
            if (cui_button(ui, "SVG", .size = CUI_SIZE_SM, .variant = CUI_BUTTON_GHOST,
                           .tooltip = "Save board.svg, for a slide"))
                cui_toast(ui, export_svg(g, "board.svg") ? "Saved board.svg in the working folder"
                                                          : "Could not write board.svg");
        }
        cui_row(ui, .width = CUI_FILL, .height = CUI_GROW(1), .gap = 0) {
            cui_column(ui, .width = CUI_GROW(1), .height = CUI_FILL) {
                geo_canvas cv = { g, cui_make_id(ui, "geo-wheel") };
                cui_canvas_result res = cui_canvas(ui, "board", CUI_FILL, CUI_FILL, paint_board, &cv, sizeof cv);
                if (res.rect.w > 4 && res.rect.h > 4) g->rect = res.rect;
                handle_board(ui, g, g->rect, cv.wheel);
            }
            cui_column(ui, .width = CUI_PX(300), .height = CUI_FILL, .pad = 16, .gap = 10, .bg = CUI_COLOR_SURFACE) {
                panel(ui, g);
            }
        }
        cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 8, .gap = 12, .align = CUI_ALIGN_CENTER,
                .bg = CUI_COLOR_SURFACE) {
            cui_text(ui, g->status, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_spacer(ui);
            double wx, wy;
            to_world(g, cui_mouse_pos(ui), &wx, &wy);
            char pos[64];
            snprintf(pos, sizeof pos, "x %.2f   y %.2f   %.0f%%", wx, wy, g->zoom * 100);
            cui_text(ui, pos, .size = 12, .font = CUI_FONT_MONO, .color = CUI_COLOR_TEXT_MUTED);
        }
    }
}

/* --- a headless check of the construction math --------------------------- */

static int find_dependent(const geo *g) {
    for (int i = 0; i < g->count; i++)
        if (g->objs[i].alive && g->objs[i].kind == OBJ_POINT && g->objs[i].def != DEF_FREE) return i;
    return -1;
}

static int find_kind(const geo *g, obj_kind kind) {
    for (int i = g->count - 1; i >= 0; i--)
        if (g->objs[i].alive && g->objs[i].kind == kind) return i;
    return -1;
}

static int check_case(const char *name, bool ok) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", name);
    return ok ? 0 : 1;
}

static int self_check(void) {
    static geo g;
    int failures = 0;
    reset(&g);
    g.rect = (cui_rect){ 0, 0, 900, 700 };
    recompute(&g);
    int dep = find_dependent(&g), line = find_kind(&g, OBJ_LINE);
    failures += check_case("seed builds an intersection", dep >= 0 && g.objs[dep].valid);
    if (dep < 0 || line < 0) return 1;
    double first_x = g.objs[dep].x, first_y = g.objs[dep].y;
    failures += check_case("the intersection is not the circle's rim point",
                           hypot(first_x - g.objs[1].x, first_y - g.objs[1].y) > 0.5);
    g.objs[0].x = -1.1;   /* drag the circle's centre */
    g.objs[0].y = -1.3;
    recompute(&g);
    failures += check_case("the intersection follows a dragged parent",
                           g.objs[dep].valid && hypot(g.objs[dep].x - first_x, g.objs[dep].y - first_y) > 0.05);
    geo_obj *l = &g.objs[line];
    g.objs[l->a].x = 0; g.objs[l->a].y = 30;
    g.objs[l->b].x = 5; g.objs[l->b].y = 30;
    recompute(&g);
    failures += check_case("a line that misses the circle leaves the point undefined", !g.objs[dep].valid);
    delete_at(&g, line);
    failures += check_case("deleting a parent deletes what was built on it", !g.objs[dep].alive);
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    static geo g;
    if (argc > 1 && strcmp(argv[1], "--check") == 0) return self_check();
    if (argc > 1 && strcmp(argv[1], "--bench") == 0)
        return bench_frames(argc > 2 ? atoi(argv[2]) : 240, !(argc > 3 && strcmp(argv[3], "gl") == 0),
                            argc > 4 ? atoi(argv[4]) : 1200, argc > 5 ? atoi(argv[5]) : 800);
    if (argc > 2 && strcmp(argv[1], "--export") == 0) {
        reset(&g);
        g.rect = (cui_rect){ 0, 0, 900, 700 };
        recompute(&g);
        if (!export_svg(&g, argv[2])) { printf("could not write %s\n", argv[2]); return 1; }
        printf("wrote %s\n", argv[2]);
        return 0;
    }
    if (argc > 2 && strcmp(argv[1], "--json") == 0) {
        reset(&g);
        g.rect = (cui_rect){ 0, 0, 900, 700 };
        recompute(&g);
        if (!export_json(&g, argv[2])) { printf("could not write %s\n", argv[2]); return 1; }
        printf("wrote %s\n", argv[2]);
        return 0;
    }
    reset(&g);
    return cui_app_run(&(cui_app_desc){ .title = "Geometry", .width = 1200, .height = 800,
                                        .theme = CUI_THEME_LIGHT, .accent = CUI_ACCENT_BLUE },
                       frame, &g);
}
