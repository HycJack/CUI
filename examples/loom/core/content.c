/* content: what the demo says, in one place.
 *
 * Nothing here is a plugin: it is the material the plugins are given. Rename a
 * chat or add a source and three or four plugins follow without knowing about
 * each other. */
#include "core/content.h"

const cui_model loom_models[] = {
    { "Atlas", "Longer answers, reads files and code", "New", CUI_ICON_LAYERS },
    { "Atlas Fast", "Short answers in about a second", NULL, CUI_ICON_ZAP },
    { "Atlas Mini", "Runs on your own machine", NULL, CUI_ICON_BOX },
};

const cui_source loom_sources[] = {
    { "Immediate mode GUIs and why they keep coming back", "https://fieldnotes.dev/immediate-mode", "Retained and immediate mode toolkits and the trade offs between them." },
    { "Notes on subpixel text positioning", "https://glyphlab.io/notes/subpixel", "Shaping, hinting and subpixel positioning explained with examples." },
    { "Spring physics for interface motion", "https://motionbook.dev/springs", "Why spring physics feel more natural than cubic beziers for interface motion." },
};

const char loom_opening_question[] = "Why do immediate mode toolkits feel so fast? Cite a few sources.";

const char loom_answer_text[] =
    "Mostly because they do very little per frame. The interface is rebuilt from your data each frame, laid out "
    "in one pass and drawn in a handful of batches, so there is no tree of widget objects to keep in sync.\n\n"
    "Text is the expensive part, which is why glyphs are rasterized once into an atlas and reused. And motion "
    "feels quick when it is driven by springs that respond to input at once, instead of fixed length curves.";

const loom_chat_row loom_chats_today[] = {
    { "Why immediate mode feels fast", "2m" },
    { "Quarterly report summary", "1h" },
    { "Spring presets for menus", "3h" },
};
const loom_chat_row loom_chats_week[] = {
    { "Gantt chart layout ideas", "Tue" },
    { "Kanban drag and drop", "Mon" },
    { "Color palette for charts", "Sun" },
    { "Release notes draft", "Fri" },
};
