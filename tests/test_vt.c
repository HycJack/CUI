/* Tests for the raw VT grid: text placement, cursor movement, erase, colors,
 * scroll regions, the alternate screen, wide characters, resize, replies,
 * keys and the offscreen view with a drag selection. */
#include <cui/cui.h>
#include <cui/cui_render.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(condition) do { checks++; if (!(condition)) { failed++; \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); } } while (0)
#define CHECK_STR(a, b) do { checks++; if (strcmp((a), (b)) != 0) { failed++; \
    fprintf(stderr, "%s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); } } while (0)

static void write_str(cui_vt *vt, const char *s) { cui_vt_write(vt, s, -1); }

static void test_text_and_cursor(void) {
    cui_vt *vt = cui_vt_create(10, 3);
    CHECK(vt != NULL);
    write_str(vt, "hello\r\nworld");
    char line[64];
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "hello");
    cui_vt_line(vt, 1, line, sizeof line);
    CHECK_STR(line, "world");
    int col = -1, row = -1;
    cui_vt_cursor(vt, &col, &row);
    CHECK(col == 5 && row == 1);
    cui_vt_destroy(vt);
}

static void test_cursor_and_erase(void) {
    cui_vt *vt = cui_vt_create(10, 3);
    write_str(vt, "abcdef\x1b[3D");
    write_str(vt, "X");
    char line[64];
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "abcXef");
    write_str(vt, "\x1b[K");
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "abcX");
    write_str(vt, "\x1b[2J\x1b[H");
    write_str(vt, "one\r\ntwo\r\nthree");
    write_str(vt, "\x1b[2;3H\x1b[1K");
    cui_vt_line(vt, 1, line, sizeof line);
    CHECK_STR(line, "");
    write_str(vt, "\x1b[2J");
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "");
    cui_vt_destroy(vt);
}

static void test_colors_do_not_enter_text(void) {
    cui_vt *vt = cui_vt_create(20, 2);
    write_str(vt, "a\x1b[31;1mb\x1b[38;2;10;20;30mc\x1b[0md");
    char line[64];
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "abcd");
    cui_vt_destroy(vt);
}

static void test_scroll_region(void) {
    cui_vt *vt = cui_vt_create(10, 3);
    write_str(vt, "a\r\nb\r\nc\r\nd\r\ne");
    char line[64];
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "c");
    cui_vt_line(vt, 1, line, sizeof line);
    CHECK_STR(line, "d");
    cui_vt_line(vt, 2, line, sizeof line);
    CHECK_STR(line, "e");

    write_str(vt, "\x1b[2J\x1b[H");
    write_str(vt, "top\r\nmid\r\nbottom");
    write_str(vt, "\x1b[1;2r\x1b[1;1H\x1bM");
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "");
    cui_vt_line(vt, 1, line, sizeof line);
    CHECK_STR(line, "top");
    cui_vt_line(vt, 2, line, sizeof line);
    CHECK_STR(line, "bottom");
    cui_vt_destroy(vt);
}

static void test_alt_screen(void) {
    cui_vt *vt = cui_vt_create(10, 2);
    write_str(vt, "main");
    write_str(vt, "\x1b[?1049h");
    write_str(vt, "alt");
    char line[64];
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "alt");
    write_str(vt, "\x1b[?1049l");
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "main");
    int col = -1, row = -1;
    cui_vt_cursor(vt, &col, &row);
    CHECK(col == 4 && row == 0);
    cui_vt_destroy(vt);
}

static void test_wide_and_combining(void) {
    cui_vt *vt = cui_vt_create(10, 2);
    write_str(vt, "\xe4\xbd\xa0\xe5\xa5\xbd");
    int col = -1, row = -1;
    cui_vt_cursor(vt, &col, &row);
    CHECK(col == 4 && row == 0);
    char line[64];
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "\xe4\xbd\xa0\xe5\xa5\xbd");
    write_str(vt, "\x1b[1;4HX");
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK(strcmp(line, "\xe4\xbd\xa0 X") == 0);

    write_str(vt, "\x1b[2J\x1b[He\xcc\x81");
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "e\xcc\x81");
    cui_vt_cursor(vt, &col, &row);
    CHECK(col == 1);
    cui_vt_destroy(vt);
}

static void test_resize(void) {
    cui_vt *vt = cui_vt_create(10, 3);
    write_str(vt, "hello\r\nworld");
    cui_vt_resize(vt, 20, 4);
    char line[64];
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "hello");
    cui_vt_line(vt, 1, line, sizeof line);
    CHECK_STR(line, "world");
    CHECK(cui_vt_cols(vt) == 20 && cui_vt_rows(vt) == 4);
    cui_vt_resize(vt, 5, 3);
    cui_vt_line(vt, 0, line, sizeof line);
    CHECK_STR(line, "hello");
    cui_vt_destroy(vt);
}

static void test_title_and_reply(void) {
    cui_vt *vt = cui_vt_create(10, 2);
    write_str(vt, "\x1b]0;loom\x07");
    CHECK_STR(cui_vt_title(vt), "loom");
    write_str(vt, "\x1b[6n");
    char reply[64];
    int n = cui_vt_read_reply(vt, reply, sizeof reply);
    CHECK(n > 0);
    CHECK_STR(reply, "\x1b[1;1R");
    CHECK(cui_vt_read_reply(vt, reply, sizeof reply) == 0);
    cui_vt_destroy(vt);
}

static void test_keys(void) {
    cui_vt *vt = cui_vt_create(80, 24);
    cui_vt_key_result r = cui_vt_key(vt, CUI_KEY_ENTER, 0, true);
    CHECK(r.consumed && r.len == 1 && r.bytes[0] == '\r');
    r = cui_vt_key(vt, CUI_KEY_C, CUI_MOD_CTRL, true);
    CHECK(r.consumed && r.len == 1 && r.bytes[0] == 3);
    r = cui_vt_key(vt, CUI_KEY_A, 0, true);
    CHECK(!r.consumed && r.len == 0);
    r = cui_vt_key(vt, CUI_KEY_UP, 0, true);
    CHECK(r.consumed && r.len == 3 && memcmp(r.bytes, "\x1b[A", 3) == 0);
    r = cui_vt_key(vt, CUI_KEY_TAB, CUI_MOD_SHIFT, true);
    CHECK(r.consumed && r.len == 3 && memcmp(r.bytes, "\x1b[Z", 3) == 0);
    r = cui_vt_key(vt, CUI_KEY_DELETE, 0, true);
    CHECK(r.consumed && r.len == 4 && memcmp(r.bytes, "\x1b[3~", 4) == 0);
    r = cui_vt_key(vt, CUI_KEY_PAGE_UP, 0, true);
    CHECK(r.consumed && r.len == 4 && memcmp(r.bytes, "\x1b[5~", 4) == 0);
    r = cui_vt_key(vt, CUI_KEY_UP, 0, false);
    CHECK(r.consumed && r.len == 0);
    write_str(vt, "\x1b[?1h");
    r = cui_vt_key(vt, CUI_KEY_UP, 0, true);
    CHECK(r.consumed && r.len == 3 && memcmp(r.bytes, "\x1bOA", 3) == 0);
    cui_vt_destroy(vt);
}

typedef struct {
    cui_sw_renderer *sw;
    cui_ctx *ui;
    unsigned char *pixels;
} shot;

static int shot_open(shot *s, float w, float h) {
    memset(s, 0, sizeof *s);
    s->sw = cui_sw_create();
    if (!s->sw) return 0;
    s->ui = cui_create(&(cui_ctx_desc){ .renderer = cui_sw_iface(s->sw), .theme = CUI_THEME_DARK });
    if (!s->ui) { cui_sw_destroy(s->sw); return 0; }
    cui_set_viewport(s->ui, w, h, 1);
    s->pixels = (unsigned char *)malloc((size_t)w * (size_t)h * 4);
    return s->pixels != NULL;
}

static void shot_close(shot *s) {
    free(s->pixels);
    if (s->ui) cui_destroy(s->ui);
    if (s->sw) cui_sw_destroy(s->sw);
}

static cui_vt_result frame(shot *s, cui_vt *vt) {
    cui_begin_frame(s->ui, 1.0f / 60.0f);
    cui_vt_result r = cui_vt_view(s->ui, "vt", vt, NULL);
    cui_end_frame(s->ui);
    return r;
}

static void test_view_and_selection(void) {
    shot s;
    CHECK(shot_open(&s, 420, 220));
    cui_vt *vt = cui_vt_create(20, 5);
    write_str(vt, "hello\r\nworld");
    frame(&s, vt);
    cui_vt_result r = frame(&s, vt);
    CHECK(r.cols >= 20 && r.rows >= 5);
    CHECK(cui_vt_cols(vt) == r.cols && cui_vt_rows(vt) == r.rows);

    float x = r.rect.x + 9, y = r.rect.y + 9;
    cui_input_mouse_move(s.ui, x, y);
    frame(&s, vt);
    cui_input_mouse_button(s.ui, CUI_MOUSE_LEFT, true);
    frame(&s, vt);
    cui_input_mouse_move(s.ui, x + 40, y);
    frame(&s, vt);
    cui_input_mouse_button(s.ui, CUI_MOUSE_LEFT, false);
    frame(&s, vt);
    char text[128];
    int n = cui_vt_selection_text(vt, text, sizeof text);
    CHECK(n >= 5 && strncmp(text, "hello", 5) == 0);

    const cui_draw_data *dd = cui_get_draw_data(s.ui);
    cui_sw_render(s.sw, dd, s.pixels, 420, 220, 420 * 4, CUI_SW_RGBA);
    bool any = false;
    for (int i = 0; i < 420 * 220 * 4 && !any; i++) any = s.pixels[i] != 0;
    CHECK(any);
    cui_vt_destroy(vt);
    shot_close(&s);
}

int main(void) {
    test_text_and_cursor();
    test_cursor_and_erase();
    test_colors_do_not_enter_text();
    test_scroll_region();
    test_alt_screen();
    test_wide_and_combining();
    test_resize();
    test_title_and_reply();
    test_keys();
    test_view_and_selection();
    if (failed) fprintf(stderr, "vt: %d of %d checks failed\n", failed, checks);
    else printf("vt: %d checks ok\n", checks);
    return failed ? 1 : 0;
}
