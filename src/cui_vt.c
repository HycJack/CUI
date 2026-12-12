/* Raw VT terminal: a bounded cell grid, a VT100/xterm parser, and a canvas
 * that paints it. The line-mode terminal in cui_terminal.c stores text and
 * replays colors; a full-screen program needs a grid instead, because cursor
 * movement, erase and scroll regions address cells, not bytes. */
#include "cui_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    CUI_VT_MAX_COLS = 240,
    CUI_VT_MAX_ROWS = 100,
    CUI_VT_SCROLLBACK = 500,
    CUI_VT_TEXT = 0, CUI_VT_ESC, CUI_VT_CSI, CUI_VT_OSC, CUI_VT_OSC_ESC,
    CUI_VT_DCS, CUI_VT_DCS_ESC,
    CUI_VT_BOLD = 1, CUI_VT_DIM = 2, CUI_VT_ITALIC = 4, CUI_VT_UNDERLINE = 8,
    CUI_VT_INVERSE = 16, CUI_VT_CONT = 32,
    CUI_VT_PARAMS = 24
};

/* A color word: 0 is the theme default, the index flag carries a palette or
 * 256-color number, and the rgb flag carries 0xRRGGBB. Keeping the palette
 * number instead of a resolved color lets the same grid follow the theme. */
#define CUI_VT_IDX 0x01000000u
#define CUI_VT_RGB 0x02000000u

typedef struct cui_vt_cell {
    char text[8];              /* one grapheme, UTF-8 */
    uint8_t width;             /* 1 or 2; 0 on a blank or a wide char's second cell */
    uint8_t flags;             /* CUI_VT_BOLD.., and CUI_VT_CONT */
    uint32_t fg, bg;
} cui_vt_cell;

struct cui_vt {
    int cols, rows;
    /* main screen: a ring that also holds the scrollback */
    cui_vt_cell *main_cells;
    int main_cap, main_first, main_count;
    /* alternate screen: plain rows, no scrollback */
    cui_vt_cell *alt_cells;
    bool alt;
    int cx, cy;
    bool wrap_pending, autowrap, cursor_visible, app_cursor, insert_mode, newline_mode;
    bool bracketed_paste;
    int top, bottom;           /* scroll region, inclusive */
    uint32_t fg, bg;
    uint8_t flags;
    int view_top;              /* lines of scrollback above the screen */
    bool bell;
    char title[128];
    /* parser */
    int mode;
    int params[CUI_VT_PARAMS], np, cur;
    bool has_cur, csi_colon;
    char priv, inter;
    char osc[256];
    int osc_n;
    char utf8[4];
    int utf8_n, utf8_need;
    char reply[256];
    int reply_n;
    /* saved cursor for ESC 7/8, CSI s/u and the alternate screen */
    int save_cx, save_cy;
    uint32_t save_fg, save_bg;
    uint8_t save_flags;
    /* selection, in screen cells, only while the view is at the bottom */
    bool sel_active, selecting;
    int sel_ar, sel_ac, sel_br, sel_bc;
};

/* ------------------------------------------------------------------------ */
/* Grid                                                                     */
/* ------------------------------------------------------------------------ */

static void cui__vt_blank(cui_vt_cell *c) { memset(c, 0, sizeof *c); }

static cui_vt_cell *cui__vt_main_row(cui_vt *v, int index) {
    return v->main_cells + (size_t)(((v->main_first + index) % v->main_cap) * v->cols);
}

static cui_vt_cell *cui__vt_screen_row(cui_vt *v, int row) {
    if (v->alt) return v->alt_cells + (size_t)row * v->cols;
    if (v->main_count < v->rows) return v->main_cells;   /* not possible after create */
    return cui__vt_main_row(v, v->main_count - v->rows + row);
}

static cui_vt_cell *cui__vt_view_row(cui_vt *v, int row) {
    if (v->alt) return v->alt_cells + (size_t)row * v->cols;
    return cui__vt_main_row(v, v->main_count - v->rows - v->view_top + row);
}

static void cui__vt_clear_row(cui_vt_cell *row, int cols) {
    memset(row, 0, (size_t)cols * sizeof *row);
}

/* Clearing one half of a wide character clears the other half too, so a later
 * draw cannot leave a stray glyph or a hole with the old background. */
static void cui__vt_erase(cui_vt_cell *row, int cols, int col) {
    if (col < 0 || col >= cols) return;
    if (row[col].flags & CUI_VT_CONT) {
        if (col > 0) cui__vt_blank(&row[col - 1]);
    } else if (row[col].width == 2 && col + 1 < cols) {
        cui__vt_blank(&row[col + 1]);
    }
    cui__vt_blank(&row[col]);
}

static void cui__vt_erase_range(cui_vt_cell *row, int cols, int c0, int c1) {
    if (c0 < 0) c0 = 0;
    if (c1 > cols) c1 = cols;
    for (int c = c0; c < c1; c++) cui__vt_erase(row, cols, c);
}

static void cui__vt_scroll_up(cui_vt *v, int top, int bottom, int n) {
    int height = bottom - top + 1;
    if (n <= 0 || height <= 0) return;
    if (n > height) n = height;
    if (!v->alt && top == 0 && bottom == v->rows - 1) {
        /* The whole screen scrolled: grow the ring instead of copying rows.
         * The row that leaves the top becomes scrollback; when the ring is
         * full the oldest line is dropped, so memory never grows. */
        for (int k = 0; k < n; k++) {
            if (v->main_count < v->main_cap) v->main_count++;
            else v->main_first = (v->main_first + 1) % v->main_cap;
            cui__vt_clear_row(cui__vt_screen_row(v, v->rows - 1), v->cols);
        }
        if (v->view_top > 0) {
            int max = v->main_count - v->rows;
            v->view_top = CUI_MIN(v->view_top + n, max);
        }
        return;
    }
    for (int r = top; r <= bottom - n; r++) {
        memcpy(cui__vt_screen_row(v, r), cui__vt_screen_row(v, r + n),
               (size_t)v->cols * sizeof(cui_vt_cell));
    }
    for (int r = bottom - n + 1; r <= bottom; r++)
        cui__vt_clear_row(cui__vt_screen_row(v, r), v->cols);
}

static void cui__vt_scroll_down(cui_vt *v, int top, int bottom, int n) {
    int height = bottom - top + 1;
    if (n <= 0 || height <= 0) return;
    if (n > height) n = height;
    for (int r = bottom; r >= top + n; r--) {
        memcpy(cui__vt_screen_row(v, r), cui__vt_screen_row(v, r - n),
               (size_t)v->cols * sizeof(cui_vt_cell));
    }
    for (int r = top; r < top + n; r++)
        cui__vt_clear_row(cui__vt_screen_row(v, r), v->cols);
}

static void cui__vt_linefeed(cui_vt *v) {
    v->wrap_pending = false;
    if (v->newline_mode) v->cx = 0;
    if (v->cy == v->bottom) cui__vt_scroll_up(v, v->top, v->bottom, 1);
    else if (v->cy < v->rows - 1) v->cy++;
}

static void cui__vt_reverse_index(cui_vt *v) {
    v->wrap_pending = false;
    if (v->cy == v->top) cui__vt_scroll_down(v, v->top, v->bottom, 1);
    else if (v->cy > 0) v->cy--;
}

static void cui__vt_reset_region(cui_vt *v) {
    v->top = 0;
    v->bottom = v->rows - 1;
}

static void cui__vt_cancel_wrap(cui_vt *v) { v->wrap_pending = false; }

/* Cells that are wide or their second half are touched before a write so the
 * previous character disappears whole. */
static void cui__vt_touch(cui_vt_cell *row, int cols, int col) {
    if (col < 0 || col >= cols) return;
    if (row[col].flags & CUI_VT_CONT) {
        if (col > 0) cui__vt_blank(&row[col - 1]);
    } else if (row[col].width == 2 && col + 1 < cols) {
        cui__vt_blank(&row[col + 1]);
    }
    cui__vt_blank(&row[col]);
}

static int cui__vt_width(uint32_t cp) {
    if (cp == 0) return 0;
    if (cp < 32 || (cp >= 0x7f && cp < 0xa0)) return 0;
    /* zero width: combining marks, joiners and variation selectors */
    if (cp == 0x200b || cp == 0x200c || cp == 0x200d || cp == 0x2060 || cp == 0xfeff) return 0;
    if ((cp >= 0x0300 && cp <= 0x036f) || (cp >= 0x1ab0 && cp <= 0x1aff) ||
        (cp >= 0x1dc0 && cp <= 0x1dff) || (cp >= 0x20d0 && cp <= 0x20ff) ||
        (cp >= 0xfe20 && cp <= 0xfe2f)) return 0;
    /* double width: CJK, Hangul, full-width forms, emoji */
    if ((cp >= 0x1100 && cp <= 0x115f) || (cp >= 0x2e80 && cp <= 0x303e) ||
        (cp >= 0x3041 && cp <= 0x33ff) || (cp >= 0x3400 && cp <= 0x4dbf) ||
        (cp >= 0x4e00 && cp <= 0x9fff) || (cp >= 0xa000 && cp <= 0xa4cf) ||
        (cp >= 0xa960 && cp <= 0xa97f) || (cp >= 0xac00 && cp <= 0xd7a3) ||
        (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xfe10 && cp <= 0xfe19) ||
        (cp >= 0xfe30 && cp <= 0xfe6f) || (cp >= 0xff00 && cp <= 0xff60) ||
        (cp >= 0xffe0 && cp <= 0xffe6) || (cp >= 0x1f000 && cp <= 0x1faff) ||
        (cp >= 0x20000 && cp <= 0x3fffd)) return 2;
    return 1;
}

static void cui__vt_reply(cui_vt *v, const char *s) {
    int n = (int)strlen(s);
    if (v->reply_n + n > (int)sizeof v->reply) n = (int)sizeof v->reply - v->reply_n;
    if (n > 0) { memcpy(v->reply + v->reply_n, s, (size_t)n); v->reply_n += n; }
}

static void cui__vt_put(cui_vt *v, uint32_t cp) {
    int w = cui__vt_width(cp);
    if (w == 0) {
        /* A combining mark rides on the cell before the cursor, or on the base
         * of a wide character when the cursor sits on its second half. */
        int col = v->cx - 1;
        if (col >= 0) {
            cui_vt_cell *row = cui__vt_screen_row(v, v->cy);
            if (row[col].flags & CUI_VT_CONT) col--;
            if (col >= 0 && col < v->cols) {
                size_t used = strlen(row[col].text), need;
                char enc[4];
                need = (size_t)cui__utf8_encode(cp, enc);
                if (used + need < sizeof row[col].text) memcpy(row[col].text + used, enc, need);
            }
        }
        return;
    }
    if (v->wrap_pending) {
        if (v->autowrap) { v->cx = 0; cui__vt_linefeed(v); }
        v->wrap_pending = false;
    }
    if (w == 2 && v->cx >= v->cols - 1) {
        if (v->autowrap) { v->cx = 0; cui__vt_linefeed(v); }
        else w = 1;
    }
    cui_vt_cell *row = cui__vt_screen_row(v, v->cy);
    cui__vt_touch(row, v->cols, v->cx);
    cui_vt_cell *c = &row[v->cx];
    cui__utf8_encode(cp, c->text);
    c->width = (uint8_t)w;
    c->flags = v->flags;
    c->fg = v->fg;
    c->bg = v->bg;
    if (w == 2 && v->cx + 1 < v->cols) {
        cui_vt_cell *n = &row[v->cx + 1];
        cui__vt_blank(n);
        n->flags = (uint8_t)(v->flags | CUI_VT_CONT);
        n->fg = v->fg;
        n->bg = v->bg;
    }
    v->cx += w;
    if (v->cx >= v->cols) {
        v->cx = v->cols - 1;
        if (v->autowrap) v->wrap_pending = true;
    }
}

/* ------------------------------------------------------------------------ */
/* Sequences                                                                */
/* ------------------------------------------------------------------------ */

static void cui__vt_sgr(cui_vt *v, bool colon) {
    int p[CUI_VT_PARAMS + 1], np = v->np;
    for (int i = 0; i < np; i++) p[i] = v->params[i];
    if (np == 0) { p[0] = 0; np = 1; }
    for (int k = 0; k < np; k++) {
        int c = p[k];
        if (c == 0) { v->flags = 0; v->fg = v->bg = 0; }
        else if (c == 1) v->flags |= CUI_VT_BOLD;
        else if (c == 2) v->flags |= CUI_VT_DIM;
        else if (c == 3) v->flags |= CUI_VT_ITALIC;
        else if (c == 4) v->flags |= CUI_VT_UNDERLINE;
        else if (c == 7) v->flags |= CUI_VT_INVERSE;
        else if (c == 9) { /* crossed out: not drawn, but keep the slot */ }
        else if (c == 21 || c == 22) v->flags &= (uint8_t)~(CUI_VT_BOLD | CUI_VT_DIM);
        else if (c == 23) v->flags &= (uint8_t)~CUI_VT_ITALIC;
        else if (c == 24) v->flags &= (uint8_t)~CUI_VT_UNDERLINE;
        else if (c == 25) { /* blink: not drawn */ }
        else if (c == 27) v->flags &= (uint8_t)~CUI_VT_INVERSE;
        else if (c >= 30 && c <= 37) v->fg = CUI_VT_IDX | (uint32_t)(c - 30);
        else if (c == 39) v->fg = 0;
        else if (c >= 40 && c <= 47) v->bg = CUI_VT_IDX | (uint32_t)(c - 40);
        else if (c == 49) v->bg = 0;
        else if (c >= 90 && c <= 97) v->fg = CUI_VT_IDX | (uint32_t)(c - 90 + 8);
        else if (c >= 100 && c <= 107) v->bg = CUI_VT_IDX | (uint32_t)(c - 100 + 8);
        else if (c == 38 || c == 48) {
            uint32_t col = 0;
            bool have = false;
            if (k + 1 < np && p[k + 1] == 5 && k + 2 < np) {
                col = CUI_VT_IDX | (uint32_t)(p[k + 2] & 255);
                k += 2; have = true;
            } else if (k + 1 < np && p[k + 1] == 2) {
                int base = k + 2;
                if (colon && base + 3 < np && p[base] == 0 && base + 3 < np) base++;
                if (base + 2 < np) {
                    col = CUI_VT_RGB | ((uint32_t)(p[base] & 255) << 16) |
                          ((uint32_t)(p[base + 1] & 255) << 8) | (uint32_t)(p[base + 2] & 255);
                    k += base + 2 - k; have = true;
                }
            }
            if (have) { if (c == 38) v->fg = col; else v->bg = col; }
        }
    }
}

static int cui__vt_arg(const cui_vt *v, int i, int def) {
    if (i >= v->np) return def;
    return v->params[i] ? v->params[i] : def;
}

static void cui__vt_enter_alt(cui_vt *v, bool save_cursor) {
    if (save_cursor) {
        v->save_cx = v->cx; v->save_cy = v->cy;
        v->save_fg = v->fg; v->save_bg = v->bg; v->save_flags = v->flags;
    }
    if (!v->alt) {
        v->alt = true;
        for (int r = 0; r < v->rows; r++)
            cui__vt_clear_row(v->alt_cells + (size_t)r * v->cols, v->cols);
    }
    v->cx = v->cy = 0;
    v->wrap_pending = false;
    cui__vt_reset_region(v);
}

static void cui__vt_leave_alt(cui_vt *v, bool restore_cursor) {
    if (!v->alt) return;
    v->alt = false;
    v->view_top = 0;
    if (restore_cursor) {
        v->cx = CUI_CLAMP(v->save_cx, 0, v->cols - 1);
        v->cy = CUI_CLAMP(v->save_cy, 0, v->rows - 1);
        v->fg = v->save_fg; v->bg = v->save_bg; v->flags = v->save_flags;
    }
    v->wrap_pending = false;
    cui__vt_reset_region(v);
}

static void cui__vt_dec_mode(cui_vt *v, bool on) {
    for (int i = 0; i < v->np; i++) {
        switch (v->params[i]) {
        case 1: v->app_cursor = on; break;
        case 7: v->autowrap = on; break;
        case 25: v->cursor_visible = on; break;
        case 47:
        case 1047: if (on) cui__vt_enter_alt(v, false); else cui__vt_leave_alt(v, false); break;
        case 1048:
            if (on) {
                v->save_cx = v->cx; v->save_cy = v->cy;
                v->save_fg = v->fg; v->save_bg = v->bg; v->save_flags = v->flags;
            } else {
                v->cx = CUI_CLAMP(v->save_cx, 0, v->cols - 1);
                v->cy = CUI_CLAMP(v->save_cy, 0, v->rows - 1);
                v->fg = v->save_fg; v->bg = v->save_bg; v->flags = v->save_flags;
            }
            break;
        case 1049: if (on) cui__vt_enter_alt(v, true); else cui__vt_leave_alt(v, true); break;
        case 2004: v->bracketed_paste = on; break;
        case 1000: case 1002: case 1003: case 1006: case 1004:
            break;   /* recognized so the parser does not treat them as garbage */
        default: break;
        }
    }
}

static void cui__vt_csi(cui_vt *v, unsigned char final) {
    int n;
    switch (final) {
    case 'A': v->cy = CUI_MAX(v->top, v->cy - cui__vt_arg(v, 0, 1)); cui__vt_cancel_wrap(v); break;
    case 'B': v->cy = CUI_MIN(v->bottom, v->cy + cui__vt_arg(v, 0, 1)); cui__vt_cancel_wrap(v); break;
    case 'C': v->cx = CUI_MIN(v->cols - 1, v->cx + cui__vt_arg(v, 0, 1)); cui__vt_cancel_wrap(v); break;
    case 'D': v->cx = CUI_MAX(0, v->cx - cui__vt_arg(v, 0, 1)); cui__vt_cancel_wrap(v); break;
    case 'E': v->cy = CUI_MIN(v->bottom, v->cy + cui__vt_arg(v, 0, 1)); v->cx = 0; cui__vt_cancel_wrap(v); break;
    case 'F': v->cy = CUI_MAX(v->top, v->cy - cui__vt_arg(v, 0, 1)); v->cx = 0; cui__vt_cancel_wrap(v); break;
    case 'G': v->cx = CUI_CLAMP(cui__vt_arg(v, 0, 1) - 1, 0, v->cols - 1); cui__vt_cancel_wrap(v); break;
    case '`': v->cx = CUI_CLAMP(cui__vt_arg(v, 0, 1) - 1, 0, v->cols - 1); cui__vt_cancel_wrap(v); break;
    case 'd': v->cy = CUI_CLAMP(v->top + cui__vt_arg(v, 0, 1) - 1, v->top, v->bottom); cui__vt_cancel_wrap(v); break;
    case 'e': v->cy = CUI_MIN(v->bottom, v->cy + cui__vt_arg(v, 0, 1)); cui__vt_cancel_wrap(v); break;
    case 'H':
    case 'f':
        v->cy = CUI_CLAMP(cui__vt_arg(v, 0, 1) - 1, 0, v->rows - 1);
        v->cx = CUI_CLAMP(cui__vt_arg(v, 1, 1) - 1, 0, v->cols - 1);
        cui__vt_cancel_wrap(v);
        break;
    case 'J':
        n = cui__vt_arg(v, 0, 0);
        if (n == 0) {
            cui__vt_erase_range(cui__vt_screen_row(v, v->cy), v->cols, v->cx, v->cols);
            for (int r = v->cy + 1; r < v->rows; r++) cui__vt_clear_row(cui__vt_screen_row(v, r), v->cols);
        } else if (n == 1) {
            for (int r = 0; r < v->cy; r++) cui__vt_clear_row(cui__vt_screen_row(v, r), v->cols);
            cui__vt_erase_range(cui__vt_screen_row(v, v->cy), v->cols, 0, v->cx + 1);
        } else if (n == 2) {
            for (int r = 0; r < v->rows; r++) cui__vt_clear_row(cui__vt_screen_row(v, r), v->cols);
        } else if (n == 3 && !v->alt) {
            /* keep the rows on screen, drop everything older */
            v->main_first = (v->main_first + v->main_count - v->rows) % v->main_cap;
            v->main_count = v->rows;
            v->view_top = 0;
        }
        break;
    case 'K':
        n = cui__vt_arg(v, 0, 0);
        {
            cui_vt_cell *row = cui__vt_screen_row(v, v->cy);
            if (n == 0) cui__vt_erase_range(row, v->cols, v->cx, v->cols);
            else if (n == 1) cui__vt_erase_range(row, v->cols, 0, v->cx + 1);
            else if (n == 2) cui__vt_erase_range(row, v->cols, 0, v->cols);
        }
        break;
    case 'L':
        n = CUI_MIN(cui__vt_arg(v, 0, 1), v->bottom - v->cy + 1);
        if (v->cy >= v->top && v->cy <= v->bottom) cui__vt_scroll_down(v, v->cy, v->bottom, n);
        break;
    case 'M':
        n = CUI_MIN(cui__vt_arg(v, 0, 1), v->bottom - v->cy + 1);
        if (v->cy >= v->top && v->cy <= v->bottom) cui__vt_scroll_up(v, v->cy, v->bottom, n);
        break;
    case 'P':
        n = CUI_MIN(cui__vt_arg(v, 0, 1), v->cols - v->cx);
        {
            cui_vt_cell *row = cui__vt_screen_row(v, v->cy);
            memmove(row + v->cx, row + v->cx + n, (size_t)(v->cols - v->cx - n) * sizeof *row);
            cui__vt_erase_range(row, v->cols, v->cols - n, v->cols);
        }
        break;
    case '@':
        n = CUI_MIN(cui__vt_arg(v, 0, 1), v->cols - v->cx);
        {
            cui_vt_cell *row = cui__vt_screen_row(v, v->cy);
            memmove(row + v->cx + n, row + v->cx, (size_t)(v->cols - v->cx - n) * sizeof *row);
            cui__vt_erase_range(row, v->cols, v->cx, v->cx + n);
        }
        break;
    case 'X':
        n = CUI_MIN(cui__vt_arg(v, 0, 1), v->cols - v->cx);
        cui__vt_erase_range(cui__vt_screen_row(v, v->cy), v->cols, v->cx, v->cx + n);
        break;
    case 'S':
        cui__vt_scroll_up(v, v->top, v->bottom, cui__vt_arg(v, 0, 1));
        break;
    case 'T':
        cui__vt_scroll_down(v, v->top, v->bottom, cui__vt_arg(v, 0, 1));
        break;
    case 'r': {
        int top = cui__vt_arg(v, 0, 1) - 1, bottom = cui__vt_arg(v, 1, v->rows) - 1;
        if (top < 0) top = 0;
        if (bottom >= v->rows) bottom = v->rows - 1;
        if (top < bottom) {
            v->top = top; v->bottom = bottom;
            v->cx = 0; v->cy = top;
            cui__vt_cancel_wrap(v);
        }
        break;
    }
    case 's':
        v->save_cx = v->cx; v->save_cy = v->cy;
        v->save_fg = v->fg; v->save_bg = v->bg; v->save_flags = v->flags;
        break;
    case 'u':
        if (v->priv == '?') cui__vt_reply(v, "\x1b[?0u");   /* kitty keyboard: not enabled */
        else {
            v->cx = CUI_CLAMP(v->save_cx, 0, v->cols - 1);
            v->cy = CUI_CLAMP(v->save_cy, 0, v->rows - 1);
            v->fg = v->save_fg; v->bg = v->save_bg; v->flags = v->save_flags;
        }
        break;
    case 'm':
        if (v->priv == '?') { /* not SGR with a private prefix */ }
        else cui__vt_sgr(v, v->csi_colon);
        break;
    case 'h':
        if (v->priv == '?') cui__vt_dec_mode(v, true);
        else for (int i = 0; i < v->np; i++) if (v->params[i] == 4) v->insert_mode = true;
        break;
    case 'l':
        if (v->priv == '?') cui__vt_dec_mode(v, false);
        else for (int i = 0; i < v->np; i++) if (v->params[i] == 4) v->insert_mode = false;
        break;
    case 'n':
        n = cui__vt_arg(v, 0, 0);
        if (n == 5) cui__vt_reply(v, "\x1b[0n");
        else if (n == 6) {
            char buf[32];
            snprintf(buf, sizeof buf, "\x1b[%d;%dR", v->cy + 1, v->cx + 1);
            cui__vt_reply(v, buf);
        }
        break;
    case 'c':
        if (v->priv == 0) cui__vt_reply(v, "\x1b[?62;22c");
        else if (v->priv == '>') cui__vt_reply(v, "\x1b[>0;95;0c");
        break;
    default:
        break;
    }
}

static void cui__vt_osc_finish(cui_vt *v) {
    v->osc[v->osc_n < (int)sizeof v->osc ? v->osc_n : (int)sizeof v->osc - 1] = 0;
    if (v->osc_n > 2 && v->osc[0] == '0' && v->osc[1] == ';')
        snprintf(v->title, sizeof v->title, "%s", v->osc + 2);
    else if (v->osc_n > 2 && v->osc[0] == '2' && v->osc[1] == ';')
        snprintf(v->title, sizeof v->title, "%s", v->osc + 2);
}

static void cui__vt_esc(cui_vt *v, unsigned char b) {
    if (b == '[') { v->mode = CUI_VT_CSI; v->np = 0; v->cur = 0; v->has_cur = false; v->priv = 0; v->inter = 0; v->csi_colon = false; }
    else if (b == ']') { v->mode = CUI_VT_OSC; v->osc_n = 0; }
    else if (b == 'P') { v->mode = CUI_VT_DCS; }
    else if (b == '7') { v->save_cx = v->cx; v->save_cy = v->cy; v->save_fg = v->fg; v->save_bg = v->bg; v->save_flags = v->flags; v->mode = CUI_VT_TEXT; }
    else if (b == '8') {
        v->cx = CUI_CLAMP(v->save_cx, 0, v->cols - 1);
        v->cy = CUI_CLAMP(v->save_cy, 0, v->rows - 1);
        v->fg = v->save_fg; v->bg = v->save_bg; v->flags = v->save_flags;
        v->mode = CUI_VT_TEXT;
    }
    else if (b == 'D') { cui__vt_linefeed(v); v->mode = CUI_VT_TEXT; }
    else if (b == 'E') { v->cx = 0; cui__vt_linefeed(v); v->mode = CUI_VT_TEXT; }
    else if (b == 'M') { cui__vt_reverse_index(v); v->mode = CUI_VT_TEXT; }
    else if (b == 'c') { cui_vt_reset(v); v->mode = CUI_VT_TEXT; }
    else if (b == '=' || b == '>' || b == 'H' || b == '\\' || b == '^' || b == 'X') v->mode = CUI_VT_TEXT;
    else if (b >= 0x20 && b <= 0x2f) v->inter = (char)b;   /* charset or DEC screen: one more byte */
    else v->mode = CUI_VT_TEXT;
}

static void cui__vt_text_byte(cui_vt *v, unsigned char b) {
    if (v->utf8_n > 0) {
        if (b >= 0x80 && b <= 0xbf) {
            v->utf8[v->utf8_n++] = (char)b;
            if (v->utf8_n == v->utf8_need) {
                uint32_t cp = 0;
                int used = cui__utf8_decode(v->utf8, v->utf8_n, &cp);
                if (used == v->utf8_n) cui__vt_put(v, cp);
                else cui__vt_put(v, 0xfffd);
                v->utf8_n = v->utf8_need = 0;
            }
            return;
        }
        v->utf8_n = v->utf8_need = 0;
        cui__vt_put(v, 0xfffd);
        /* the byte belongs to the next character; fall through */
    }
    if (b < 0x80) {
        if (b == 0x1b) { v->mode = CUI_VT_ESC; v->inter = 0; return; }
        switch (b) {
        case 0x07: v->bell = true; return;
        case 0x08: v->cx = CUI_MAX(0, v->cx - 1); cui__vt_cancel_wrap(v); return;
        case 0x09: v->cx = CUI_MIN((v->cx / 8 + 1) * 8, v->cols - 1); cui__vt_cancel_wrap(v); return;
        case 0x0a: case 0x0b: case 0x0c: cui__vt_linefeed(v); return;
        case 0x0d: v->cx = 0; cui__vt_cancel_wrap(v); return;
        case 0x0e: case 0x0f: return;
        case 0x18: case 0x1a: v->mode = CUI_VT_TEXT; return;
        default: break;
        }
        if (b >= 0x20) cui__vt_put(v, b);
        return;
    }
    if (b == 0x9b) {
        v->mode = CUI_VT_CSI; v->np = 0; v->cur = 0; v->has_cur = false;
        v->priv = 0; v->inter = 0; v->csi_colon = false;
        return;
    }
    if (b == 0x9d) { v->mode = CUI_VT_OSC; v->osc_n = 0; return; }
    if (b == 0x90) { v->mode = CUI_VT_DCS; return; }
    int need = (b >= 0xf0) ? 4 : (b >= 0xe0) ? 3 : (b >= 0xc0) ? 2 : 0;
    if (need == 0) { cui__vt_put(v, 0xfffd); return; }
    v->utf8[0] = (char)b;
    v->utf8_n = 1;
    v->utf8_need = need;
}

/* ------------------------------------------------------------------------ */
/* Public grid                                                              */
/* ------------------------------------------------------------------------ */

static void cui__vt_fill(cui_vt *v) {
    v->cx = v->cy = 0;
    v->wrap_pending = false;
    v->autowrap = true;
    v->cursor_visible = true;
    v->app_cursor = false;
    v->insert_mode = false;
    v->newline_mode = false;
    v->bracketed_paste = false;
    v->fg = v->bg = 0;
    v->flags = 0;
    v->top = 0; v->bottom = v->rows - 1;
    v->mode = CUI_VT_TEXT;
    v->utf8_n = v->utf8_need = 0;
    v->osc_n = 0;
    v->reply_n = 0;
    v->view_top = 0;
    v->bell = false;
    v->sel_active = v->selecting = false;
}

cui_vt *cui_vt_create(int cols, int rows) {
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    cols = CUI_MIN(cols, CUI_VT_MAX_COLS);
    rows = CUI_MIN(rows, CUI_VT_MAX_ROWS);
    cui_vt *v = (cui_vt *)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->cols = cols;
    v->rows = rows;
    v->main_cap = rows + CUI_VT_SCROLLBACK;
    v->main_cells = (cui_vt_cell *)calloc((size_t)v->main_cap * cols, sizeof(cui_vt_cell));
    v->alt_cells = (cui_vt_cell *)calloc((size_t)rows * cols, sizeof(cui_vt_cell));
    if (!v->main_cells || !v->alt_cells) {
        free(v->main_cells);
        free(v->alt_cells);
        free(v);
        return NULL;
    }
    v->main_first = 0;
    v->main_count = rows;
    v->cy = 0;
    cui__vt_fill(v);
    return v;
}

void cui_vt_destroy(cui_vt *v) {
    if (!v) return;
    free(v->main_cells);
    free(v->alt_cells);
    free(v);
}

int cui_vt_cols(const cui_vt *v) { return v ? v->cols : 0; }
int cui_vt_rows(const cui_vt *v) { return v ? v->rows : 0; }
void cui_vt_cursor(const cui_vt *v, int *col, int *row) {
    if (col) *col = v ? v->cx : 0;
    if (row) *row = v ? v->cy : 0;
}
bool cui_vt_bracketed_paste(const cui_vt *v) { return v && v->bracketed_paste; }
const char *cui_vt_title(const cui_vt *v) { return v ? v->title : ""; }

int cui_vt_line(const cui_vt *v, int row, char *out, int cap) {
    if (!v || !out || cap <= 1 || row < 0 || row >= v->rows) {
        if (out && cap > 0) out[0] = 0;
        return 0;
    }
    const cui_vt_cell *cells = cui__vt_screen_row((cui_vt *)v, row);
    int n = 0, last = 0;
    for (int c = 0; c < v->cols; c++) {
        const cui_vt_cell *cell = &cells[c];
        if (cell->flags & CUI_VT_CONT) continue;
        const char *s = cell->text[0] ? cell->text : " ";
        int len = (int)strlen(s);
        if (n + len >= cap - 1) break;
        memcpy(out + n, s, (size_t)len);
        n += len;
        if (s[0] != ' ') last = n;
    }
    out[last] = 0;
    return last;
}

int cui_vt_read_reply(cui_vt *v, char *out, int cap) {
    if (!v || !out || cap <= 0) return 0;
    int n = CUI_MIN(v->reply_n, cap - 1);
    memcpy(out, v->reply, (size_t)n);
    out[n] = 0;
    if (n > 0) {
        memmove(v->reply, v->reply + n, (size_t)(v->reply_n - n));
        v->reply_n -= n;
    }
    return n;
}

void cui_vt_reset(cui_vt *v) {
    if (!v) return;
    v->alt = false;
    v->main_first = 0;
    v->main_count = v->rows;
    v->view_top = 0;
    cui__vt_clear_row(v->main_cells, v->main_cap * v->cols);
    cui__vt_clear_row(v->alt_cells, v->rows * v->cols);
    v->title[0] = 0;
    cui__vt_fill(v);
}

void cui_vt_resize(cui_vt *v, int cols, int rows) {
    if (!v) return;
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    cols = CUI_MIN(cols, CUI_VT_MAX_COLS);
    rows = CUI_MIN(rows, CUI_VT_MAX_ROWS);
    if (cols == v->cols && rows == v->rows) return;

    int old_cols = v->cols, old_rows = v->rows;
    int old_cap = v->main_cap, old_first = v->main_first, old_count = v->main_count;
    int new_cap = rows + CUI_VT_SCROLLBACK;
    cui_vt_cell *main_cells = (cui_vt_cell *)calloc((size_t)new_cap * cols, sizeof(cui_vt_cell));
    cui_vt_cell *alt_cells = (cui_vt_cell *)calloc((size_t)rows * cols, sizeof(cui_vt_cell));
    if (!main_cells || !alt_cells) { free(main_cells); free(alt_cells); return; }

    /* Keep the cursor on screen. Shrinking takes rows off the bottom when the
     * cursor is high, and off the top when it is low; growing adds blanks
     * under the content. This is what a terminal does when its window moves. */
    int main_cy = v->alt ? v->save_cy : v->cy;
    int cursor_line = old_count - old_rows + main_cy;
    if (cursor_line < 0) cursor_line = 0;
    int start = cursor_line - (rows - 1);
    if (start < 0) start = 0;
    if (start > old_count - rows) start = CUI_MAX(0, old_count - rows);
    int copy = CUI_MIN(old_count - start, rows);
    for (int i = 0; i < copy; i++) {
        const cui_vt_cell *src = v->main_cells +
            (size_t)(((old_first + start + i) % old_cap) * old_cols);
        cui_vt_cell *dst = main_cells + (size_t)i * cols;
        int n = CUI_MIN(old_cols, cols);
        memcpy(dst, src, (size_t)n * sizeof *dst);
        if (n < cols) cui__vt_blank(dst + n);
    }
    int keep = CUI_MAX(rows, copy);   /* the screen is always full; blank rows follow the text */

    int alt_start = v->cy - (rows - 1);
    if (alt_start < 0) alt_start = 0;
    if (alt_start > old_rows - rows) alt_start = CUI_MAX(0, old_rows - rows);
    int alt_rows = CUI_MIN(old_rows - alt_start, rows);
    for (int r = 0; r < alt_rows; r++) {
        const cui_vt_cell *src = v->alt_cells + (size_t)(r + alt_start) * old_cols;
        cui_vt_cell *dst = alt_cells + (size_t)r * cols;
        memcpy(dst, src, (size_t)CUI_MIN(old_cols, cols) * sizeof *dst);
    }

    free(v->main_cells);
    free(v->alt_cells);
    v->main_cells = main_cells;
    v->alt_cells = alt_cells;
    v->main_cap = new_cap;
    v->main_first = 0;
    v->main_count = keep;
    v->cols = cols;
    v->rows = rows;
    v->cx = CUI_CLAMP(v->cx, 0, cols - 1);
    v->cy = CUI_CLAMP(v->alt ? v->cy - alt_start : cursor_line - start, 0, rows - 1);
    if (v->alt) v->save_cy = CUI_CLAMP(cursor_line - start, 0, rows - 1);
    v->save_cx = CUI_CLAMP(v->save_cx, 0, cols - 1);
    v->view_top = CUI_CLAMP(v->view_top, 0, CUI_MAX(0, v->main_count - rows));
    cui__vt_reset_region(v);
    v->sel_active = v->selecting = false;
}

void cui_vt_write(cui_vt *v, const char *data, int len) {
    if (!v || !data) return;
    if (len < 0) len = (int)strlen(data);
    for (int i = 0; i < len; i++) {
        unsigned char b = (unsigned char)data[i];
        switch (v->mode) {
        case CUI_VT_TEXT:
            cui__vt_text_byte(v, b);
            break;
        case CUI_VT_ESC:
            if (v->inter) { v->mode = CUI_VT_TEXT; v->inter = 0; }
            else cui__vt_esc(v, b);
            break;
        case CUI_VT_CSI:
            if (b >= '0' && b <= '9') {
                if (v->cur < 100000) v->cur = v->cur * 10 + (b - '0');
                v->has_cur = true;
            } else if (b == ';' || b == ':') {
                if (v->np < CUI_VT_PARAMS) v->params[v->np++] = v->has_cur ? v->cur : 0;
                v->cur = 0; v->has_cur = false;
                if (b == ':') v->csi_colon = true;
            } else if ((b == '?' || b == '>' || b == '<' || b == '=') && v->np == 0 && !v->has_cur) {
                v->priv = (char)b;
            } else if (b >= 0x20 && b <= 0x2f) {
                v->inter = (char)b;
            } else if (b >= 0x40 && b <= 0x7e) {
                if (v->has_cur || v->np > 0) {
                    if (v->np < CUI_VT_PARAMS) v->params[v->np++] = v->has_cur ? v->cur : 0;
                }
                cui__vt_csi(v, b);
                v->mode = CUI_VT_TEXT;
            }
            break;
        case CUI_VT_OSC:
            if (b == 0x07) { cui__vt_osc_finish(v); v->mode = CUI_VT_TEXT; }
            else if (b == 0x1b) v->mode = CUI_VT_OSC_ESC;
            else if (v->osc_n < (int)sizeof v->osc - 1) v->osc[v->osc_n++] = (char)b;
            break;
        case CUI_VT_OSC_ESC:
            if (b == '\\') { cui__vt_osc_finish(v); v->mode = CUI_VT_TEXT; }
            else {
                if (v->osc_n < (int)sizeof v->osc - 2) { v->osc[v->osc_n++] = 0x1b; v->osc[v->osc_n++] = (char)b; }
                v->mode = CUI_VT_OSC;
            }
            break;
        case CUI_VT_DCS:
            if (b == 0x1b) v->mode = CUI_VT_DCS_ESC;
            else if (b == 0x07) v->mode = CUI_VT_TEXT;
            break;
        case CUI_VT_DCS_ESC:
            v->mode = b == '\\' ? CUI_VT_TEXT : CUI_VT_DCS;
            break;
        default:
            v->mode = CUI_VT_TEXT;
            break;
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Selection                                                                */
/* ------------------------------------------------------------------------ */

static void cui__vt_selection_order(const cui_vt *v, int *r0, int *c0, int *r1, int *c1) {
    int ar = v->sel_ar, ac = v->sel_ac, br = v->sel_br, bc = v->sel_bc;
    if (br < ar || (br == ar && bc < ac)) {
        int t = ar; ar = br; br = t;
        t = ac; ac = bc; bc = t;
    }
    *r0 = ar; *c0 = ac; *r1 = br; *c1 = bc;
}

void cui_vt_clear_selection(cui_vt *v) {
    if (!v) return;
    v->sel_active = v->selecting = false;
}

int cui_vt_selection_text(const cui_vt *v, char *out, int cap) {
    if (!v || !out || cap <= 1 || !v->sel_active) return 0;
    int r0, c0, r1, c1, n = 0;
    cui__vt_selection_order(v, &r0, &c0, &r1, &c1);
    for (int r = r0; r <= r1 && r < v->rows; r++) {
        int start = r == r0 ? c0 : 0;
        int end = r == r1 ? c1 + 1 : v->cols;
        int last = n;
        for (int c = start; c < end && c < v->cols; c++) {
            const cui_vt_cell *cell = cui__vt_screen_row((cui_vt *)v, r) + c;
            if (cell->flags & CUI_VT_CONT) continue;
            const char *s = cell->text[0] ? cell->text : " ";
            int len = (int)strlen(s);
            if (n + len >= cap - 1) { end = c; break; }
            memcpy(out + n, s, (size_t)len);
            n += len;
            if (s[0] != ' ') last = n;
        }
        n = last;
        if (r != r1 && n < cap - 1) out[n++] = '\n';
    }
    out[n] = 0;
    return n;
}

/* ------------------------------------------------------------------------ */
/* Paint                                                                    */
/* ------------------------------------------------------------------------ */

typedef struct cui__vt_paint_data {
    cui_vt *vt;
    float size;
    bool focused;
} cui__vt_paint_data;

static cui_color cui__vt_palette(cui_ctx *ui, int k) {
    static const uint32_t light[16] = { 0x27272a, 0xc4302b, 0x2e7d32, 0x9a6700, 0x1f5fbf, 0x8e3fb0, 0x0f7c84, 0x71717a,
                                        0x52525b, 0xe5484d, 0x30a46c, 0xb08300, 0x3e7bfa, 0xab4aba, 0x12a4ad, 0x18181b };
    static const uint32_t dark[16] = { 0x52525b, 0xff6b6b, 0x5bd18b, 0xf5c451, 0x6aa8ff, 0xd38cf2, 0x4fd1d9, 0xd4d4d8,
                                       0x71717a, 0xff8f8f, 0x7ee2a8, 0xffd97a, 0x93c0ff, 0xe2adf7, 0x7fe3e9, 0xfafafa };
    uint32_t c = (ui->mode == CUI_THEME_DARK ? dark : light)[k & 15];
    return cui__rgba((int)((c >> 16) & 255), (int)((c >> 8) & 255), (int)(c & 255), 255);
}

static cui_color cui__vt_color(cui_ctx *ui, uint32_t v, bool background) {
    if (!v) return background ? cui__rgba(0, 0, 0, 0) : CUI_C(ui, FOREGROUND);
    if (v & CUI_VT_RGB)
        return cui__rgba((int)((v >> 16) & 255), (int)((v >> 8) & 255), (int)(v & 255), 255);
    int n = (int)(v & 255);
    if (n < 16) return cui__vt_palette(ui, n);
    if (n < 232) {
        n -= 16;
        static const int lv[6] = { 0, 95, 135, 175, 215, 255 };
        return cui__rgba(lv[n / 36], lv[n / 6 % 6], lv[n % 6], 255);
    }
    int g = 8 + (n - 232) * 10;
    return cui__rgba(g, g, g, 255);
}

static void cui__vt_paint(cui_ctx *ui, cui_rect r, void *data) {
    cui__vt_paint_data *p = data;
    cui_vt *v = p->vt;
    if (!v) return;
    cui_color surface = ui->mode == CUI_THEME_DARK
        ? cui_mix(CUI_C(ui, BACKGROUND), CUI_C(ui, SURFACE), 0.5f)
        : CUI_C(ui, SURFACE);
    cui_draw_rect(ui, r, CUI_CORNERS(0), surface);
    float size = cui__fs(ui, p->size > 0 ? p->size : 13);
    float cw = cui__text_width(ui, CUI_FONT_MONO, size, "0", 1, true);
    if (cw <= 0) cw = size * 0.6f;
    float lh = ceilf(size * 1.35f);
    float fh = cui__font_line_height(ui, CUI_FONT_MONO, size);
    float x0 = r.x + 8, y0 = r.y + 6;
    int r0 = 0, c0 = 0, r1 = 0, c1 = 0;
    if (v->sel_active) cui__vt_selection_order(v, &r0, &c0, &r1, &c1);
    cui_color accent = cui__emphasis(ui);
    for (int row = 0; row < v->rows && y0 + (row + 1) * lh <= r.y + r.h + 0.5f; row++) {
        cui_vt_cell *cells = cui__vt_view_row(v, row);
        float y = y0 + row * lh;
        for (int col = 0; col < v->cols; col++) {
            cui_vt_cell *c = &cells[col];
            if (c->flags & CUI_VT_CONT) continue;
            float x = x0 + col * cw;
            cui_color fg = c->fg ? cui__vt_color(ui, c->fg, false) : CUI_C(ui, FOREGROUND);
            cui_color bg = c->bg ? cui__vt_color(ui, c->bg, true) : cui__rgba(0, 0, 0, 0);
            if (c->flags & CUI_VT_INVERSE) {
                cui_color t = fg;
                fg = bg.a ? bg : surface;
                bg = t;
            }
            if (bg.a) {
                float w = c->width == 2 ? cw * 2 : cw;
                cui_draw_rect(ui, (cui_rect){ x, y, w, lh }, CUI_CORNERS(0), bg);
            }
            if (v->sel_active && row >= r0 && row <= r1 &&
                (row > r0 || col >= c0) && (row < r1 || col <= c1)) {
                cui_draw_rect(ui, (cui_rect){ x, y, cw, lh }, CUI_CORNERS(0),
                              cui_alpha(accent, 0.28f));
            }
            if (c->text[0] && c->text[0] != ' ') {
                if (c->flags & CUI_VT_DIM) fg = cui_alpha(fg, 0.6f);
                float ty = y + (lh - fh) * 0.5f;
                cui_draw_text(ui, CUI_FONT_MONO, size, (cui_vec2){ x, ty }, fg,
                              c->text, (int)strlen(c->text));
                if (c->flags & CUI_VT_BOLD)
                    cui_draw_text(ui, CUI_FONT_MONO, size, (cui_vec2){ x + 0.45f, ty }, fg,
                                  c->text, (int)strlen(c->text));
                if (c->flags & CUI_VT_UNDERLINE)
                    cui_draw_rect(ui, (cui_rect){ x, y + lh - 2, cw, 1 }, CUI_CORNERS(0), fg);
            }
        }
    }
    if (p->focused && v->cursor_visible && v->view_top == 0 && !v->selecting) {
        if (fmod(cui_time(ui), 1.0) < 0.55) {
            int col = CUI_CLAMP(v->cx, 0, v->cols - 1);
            int row = CUI_CLAMP(v->cy, 0, v->rows - 1);
            float x = x0 + col * cw, y = y0 + row * lh;
            cui_draw_rect(ui, (cui_rect){ x + 1, y + 3, 2, CUI_MAX(2.0f, lh - 6) },
                          CUI_CORNERS(1), accent);
        }
        cui_request_redraw(ui);
    }
}

/* ------------------------------------------------------------------------ */
/* View                                                                     */
/* ------------------------------------------------------------------------ */

cui_vt_result cui_vt_view(cui_ctx *ui, const char *id_str, cui_vt *v, const cui_vt_opts *opts) {
    cui_vt_opts d;
    memset(&d, 0, sizeof d);
    if (!opts) opts = &d;
    cui_vt_result res;
    memset(&res, 0, sizeof res);
    if (!v) return res;
    float size = cui__fs(ui, opts->size > 0 ? opts->size : 13);
    float cw = cui__text_width(ui, CUI_FONT_MONO, size, "0", 1, true);
    if (cw <= 0) cw = size * 0.6f;
    float lh = ceilf(size * 1.35f);
    cui_id id = cui_make_id(ui, id_str ? id_str : "vt");
    cui_rect pr = cui__prev_rect(ui, id);
    if (pr.w > 16 && pr.h > 12) {
        int cols = CUI_CLAMP((int)((pr.w - 16) / cw), 20, CUI_VT_MAX_COLS);
        int rows = CUI_CLAMP((int)((pr.h - 12) / lh), 4, CUI_VT_MAX_ROWS);
        if (cols != v->cols || rows != v->rows) {
            cui_vt_resize(v, cols, rows);
            res.resized = true;
        }
    }
    bool focusable = !opts->no_input;
    cui_canvas_opts co = { .focusable = focusable, .component_input = focusable };
    cui__vt_paint_data p;
    memset(&p, 0, sizeof p);
    p.vt = v;
    p.size = opts->size > 0 ? opts->size : 13;
    p.focused = focusable && cui_component_has_input(ui, id);
    cui_canvas_result cr = cui_canvas_ex(ui, id_str ? id_str : "vt",
                                         opts->width.kind ? opts->width : CUI_FILL,
                                         opts->height > 0 ? CUI_PX(opts->height) : CUI_FILL,
                                         cui__vt_paint, &p, sizeof p, &co);
    res.id = cui_last_id(ui);
    res.rect = cr.rect;
    res.clicked = cr.clicked;
    if (focusable && cr.pressed) cui_request_component_focus(ui, res.id);
    if (focusable && cr.hovered && ui->scroll_dy != 0 && !v->alt) {
        int step = (int)(ui->scroll_dy * 3);
        if (step) {
            int max = v->main_count - v->rows;
            v->view_top = CUI_CLAMP(v->view_top + step, 0, CUI_MAX(0, max));
            v->sel_active = false;
            ui->scroll_dy = 0;
        }
    }
    if (focusable && cr.rect.w > 16 && cr.rect.h > 12) {
        int col = (int)floorf((cr.mouse.x - 8) / cw);
        int row = (int)floorf((cr.mouse.y - 6) / lh);
        bool inside = col >= 0 && col < v->cols && row >= 0 && row < v->rows && v->view_top == 0;
        if (cr.pressed && ui->mpressed[CUI_MOUSE_LEFT] && inside && !v->alt) {
            v->sel_active = v->selecting = true;
            v->sel_ar = v->sel_br = row;
            v->sel_ac = v->sel_bc = col;
        } else if (v->selecting && cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            if (inside) { v->sel_br = row; v->sel_bc = col; }
        } else if (v->selecting) {
            v->selecting = false;
            if (v->sel_ar == v->sel_br && v->sel_ac == v->sel_bc) v->sel_active = false;
        }
    }
    res.bell = v->bell;
    v->bell = false;
    res.cols = v->cols;
    res.rows = v->rows;
    return res;
}

/* ------------------------------------------------------------------------ */
/* Keys                                                                     */
/* ------------------------------------------------------------------------ */

static int cui__vt_esc_len(const char *s) { return (int)strlen(s); }

static void cui__vt_put_bytes(cui_vt_key_result *r, const char *s) {
    int n = cui__vt_esc_len(s);
    if (r->len + n > (int)sizeof r->bytes) n = (int)sizeof r->bytes - r->len;
    if (n > 0) { memcpy(r->bytes + r->len, s, (size_t)n); r->len += n; }
}

static void cui__vt_put_char(cui_vt_key_result *r, char c) {
    if (r->len < (int)sizeof r->bytes) r->bytes[r->len++] = c;
}

static void cui__vt_put_mod(cui_vt_key_result *r, const char *lead, int mods, char final) {
    int m = 1 + ((mods & CUI_MOD_SHIFT) ? 1 : 0) + ((mods & CUI_MOD_ALT) ? 2 : 0) +
            ((mods & CUI_MOD_CTRL) ? 4 : 0);
    char buf[32];
    if (m > 1) snprintf(buf, sizeof buf, "%s1;%d%c", lead, m, final);
    else snprintf(buf, sizeof buf, "%s%c", lead, final);
    cui__vt_put_bytes(r, buf);
}

static void cui__vt_put_tilde(cui_vt_key_result *r, int number, int mods) {
    int m = 1 + ((mods & CUI_MOD_SHIFT) ? 1 : 0) + ((mods & CUI_MOD_ALT) ? 2 : 0) +
            ((mods & CUI_MOD_CTRL) ? 4 : 0);
    char buf[32];
    if (m > 1) snprintf(buf, sizeof buf, "\x1b[%d;%d~", number, m);
    else snprintf(buf, sizeof buf, "\x1b[%d~", number);
    cui__vt_put_bytes(r, buf);
}

cui_vt_key_result cui_vt_key(cui_vt *v, cui_key key, int mods, bool down) {
    cui_vt_key_result r;
    memset(&r, 0, sizeof r);
    if (!v || key == CUI_KEY_NONE) return r;
    bool ctrl = (mods & CUI_MOD_CTRL) != 0;
    bool shift = (mods & CUI_MOD_SHIFT) != 0;
    bool alt = (mods & CUI_MOD_ALT) != 0;

    /* Plain text keys are left for the host's TEXT event. Ctrl and the
     * non-text keys below are ours even on key-up, so no widget also acts. */
    bool text_key = (key >= CUI_KEY_A && key <= CUI_KEY_Z) ||
                    (key >= CUI_KEY_0 && key <= CUI_KEY_9) ||
                    key == CUI_KEY_SPACE || key == CUI_KEY_MINUS || key == CUI_KEY_EQUAL ||
                    key == CUI_KEY_COMMA || key == CUI_KEY_PERIOD || key == CUI_KEY_SLASH ||
                    key == CUI_KEY_LEFT_BRACKET || key == CUI_KEY_RIGHT_BRACKET ||
                    key == CUI_KEY_SEMICOLON || key == CUI_KEY_APOSTROPHE ||
                    key == CUI_KEY_BACKSLASH || key == CUI_KEY_GRAVE;
    if (text_key && !ctrl) return r;

    r.consumed = true;
    if (!down) return r;
    if (ctrl && key >= CUI_KEY_A && key <= CUI_KEY_Z) {
        cui__vt_put_char(&r, (char)(key - CUI_KEY_A + 1));
        return r;
    }
    if (ctrl && key == CUI_KEY_SPACE) { cui__vt_put_char(&r, 0); return r; }
    if (ctrl && key == CUI_KEY_LEFT_BRACKET) { cui__vt_put_char(&r, 0x1b); return r; }
    if (ctrl && key == CUI_KEY_BACKSLASH) { cui__vt_put_char(&r, 0x1c); return r; }
    if (ctrl && key == CUI_KEY_RIGHT_BRACKET) { cui__vt_put_char(&r, 0x1d); return r; }
    if (ctrl && key == CUI_KEY_BACKSPACE) { cui__vt_put_char(&r, 0x08); return r; }
    switch (key) {
    case CUI_KEY_ENTER: cui__vt_put_char(&r, '\r'); break;
    case CUI_KEY_TAB: if (shift) cui__vt_put_bytes(&r, "\x1b[Z"); else cui__vt_put_char(&r, '\t'); break;
    case CUI_KEY_ESCAPE: cui__vt_put_char(&r, 0x1b); break;
    case CUI_KEY_BACKSPACE: cui__vt_put_char(&r, 0x7f); break;
    case CUI_KEY_DELETE: cui__vt_put_tilde(&r, 3, mods); break;
    case CUI_KEY_LEFT:
        if (v->app_cursor && !shift && !alt && !ctrl) cui__vt_put_bytes(&r, "\x1bOD");
        else cui__vt_put_mod(&r, "\x1b[", mods, 'D');
        break;
    case CUI_KEY_RIGHT:
        if (v->app_cursor && !shift && !alt && !ctrl) cui__vt_put_bytes(&r, "\x1bOC");
        else cui__vt_put_mod(&r, "\x1b[", mods, 'C');
        break;
    case CUI_KEY_UP:
        if (v->app_cursor && !shift && !alt && !ctrl) cui__vt_put_bytes(&r, "\x1bOA");
        else cui__vt_put_mod(&r, "\x1b[", mods, 'A');
        break;
    case CUI_KEY_DOWN:
        if (v->app_cursor && !shift && !alt && !ctrl) cui__vt_put_bytes(&r, "\x1bOB");
        else cui__vt_put_mod(&r, "\x1b[", mods, 'B');
        break;
    case CUI_KEY_HOME:
        if (v->app_cursor && !shift && !alt && !ctrl) cui__vt_put_bytes(&r, "\x1bOH");
        else cui__vt_put_mod(&r, "\x1b[", mods, 'H');
        break;
    case CUI_KEY_END:
        if (v->app_cursor && !shift && !alt && !ctrl) cui__vt_put_bytes(&r, "\x1bOF");
        else cui__vt_put_mod(&r, "\x1b[", mods, 'F');
        break;
    case CUI_KEY_PAGE_UP: cui__vt_put_tilde(&r, 5, mods); break;
    case CUI_KEY_PAGE_DOWN: cui__vt_put_tilde(&r, 6, mods); break;
    case CUI_KEY_F1: cui__vt_put_bytes(&r, "\x1bOP"); break;
    case CUI_KEY_F2: cui__vt_put_bytes(&r, "\x1bOQ"); break;
    case CUI_KEY_F3: cui__vt_put_bytes(&r, "\x1bOR"); break;
    case CUI_KEY_F4: cui__vt_put_bytes(&r, "\x1bOS"); break;
    case CUI_KEY_F5: cui__vt_put_tilde(&r, 15, mods); break;
    case CUI_KEY_F6: cui__vt_put_tilde(&r, 17, mods); break;
    case CUI_KEY_F7: cui__vt_put_tilde(&r, 18, mods); break;
    case CUI_KEY_F8: cui__vt_put_tilde(&r, 19, mods); break;
    case CUI_KEY_F9: cui__vt_put_tilde(&r, 20, mods); break;
    case CUI_KEY_F10: cui__vt_put_tilde(&r, 21, mods); break;
    case CUI_KEY_F11: cui__vt_put_tilde(&r, 23, mods); break;
    case CUI_KEY_F12: cui__vt_put_tilde(&r, 24, mods); break;
    default:
        r.consumed = false;
        break;
    }
    return r;
}
