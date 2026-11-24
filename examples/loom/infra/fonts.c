/* The faces worth trying, per system, in the order a window would pick them. */

#include "infra/fonts.h"

#include <stdio.h>
#include <stdlib.h>

#define LOOM_FONT_PATH 512
#define LOOM_FONT_TRIES 6

static char g_face[LOOM_FONT_PATH];

/* Windows keeps its UI font in the Fonts directory, and %WINDIR% is not always
 * C:. YaHei first: it is what the system itself draws with, and it covers
 * Simplified Chinese and kana. The rest are the older faces, then the ones a
 * machine that stripped YaHei may still carry. */
static int loom_font_list(char paths[LOOM_FONT_TRIES][LOOM_FONT_PATH]) {
    int n = 0;
#if defined(_WIN32)
    const char *dir = getenv("WINDIR");
    if (!dir || !*dir) dir = getenv("SystemRoot");
    if (!dir || !*dir) dir = "C:/Windows";
    static const char *const names[] = { "msyh.ttc", "msyhl.ttc", "Deng.ttf", "simhei.ttf", "simsun.ttc" };
    for (int i = 0; i < 5 && n < LOOM_FONT_TRIES; i++)
        snprintf(paths[n++], LOOM_FONT_PATH, "%s/Fonts/%s", dir, names[i]);
#elif defined(__APPLE__)
    snprintf(paths[n++], LOOM_FONT_PATH, "%s", "/System/Library/Fonts/PingFang.ttc");
    snprintf(paths[n++], LOOM_FONT_PATH, "%s", "/System/Library/Fonts/Hiragino Sans GB.ttc");
    snprintf(paths[n++], LOOM_FONT_PATH, "%s", "/Library/Fonts/Arial Unicode.ttf");
#else
    snprintf(paths[n++], LOOM_FONT_PATH, "%s", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc");
    snprintf(paths[n++], LOOM_FONT_PATH, "%s", "/usr/share/fonts/opentype/noto/NotoSansCJKsc-Regular.otf");
    snprintf(paths[n++], LOOM_FONT_PATH, "%s", "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc");
    snprintf(paths[n++], LOOM_FONT_PATH, "%s", "/usr/share/fonts/truetype/arphic/uming.ttc");
#endif
    return n;
}

const char *loom_fonts_install(cui_ctx *ui) {
    /* Per context, not per process: the fallback hangs off the font data of one
     * cui_ctx, and a second window (or a test harness's second context) starts
     * with the embedded faces only. Cheap to call every frame: after the first,
     * it is one pointer compare. */
    static cui_ctx *done;
    if (done == ui) return g_face[0] ? g_face : NULL;
    done = ui;
    g_face[0] = 0;
    char paths[LOOM_FONT_TRIES][LOOM_FONT_PATH];
    int n = loom_font_list(paths);
    for (int i = 0; i < n; i++) {
        cui_font face = cui_font_load_file(ui, paths[i]);
        if (face < 0) continue;   /* not on this machine, or not a face stb can read */
        cui_font_add_fallback(ui, CUI_FONT_BODY, face);
        cui_font_add_fallback(ui, CUI_FONT_MEDIUM, face);
        cui_font_add_fallback(ui, CUI_FONT_DISPLAY, face);
        cui_font_add_fallback(ui, CUI_FONT_MONO, face);
        snprintf(g_face, sizeof g_face, "%s", paths[i]);
        return g_face;
    }
    return NULL;
}

const char *loom_fonts_face(void) { return g_face[0] ? g_face : NULL; }
