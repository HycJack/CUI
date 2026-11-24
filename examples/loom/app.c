/* The composition root: the bundle, the patches, and the frame.
 *
 * This is the only file that knows the plugin set. The kernel is handed the
 * list once and never learns a plugin name; a plugin never learns who else is
 * in the program. Turning a switch in the manager flips a byte in the kernel's
 * instance table, and the next frame is a different composition. */
#include "app.h"
#include "core/content.h"
#include "infra/config.h"
#include "infra/fonts.h"
#include "infra/platform.h"
#include "infra/session.h"
#include "plugins/plugins.h"

#include <cui/cui.h>

/* insert order is apply order; the shell goes first so it owns the frame. */
static const loom_plugin *const loom_bundle[] = {
    &loom_plugin_shell, &loom_plugin_topbar, &loom_plugin_sidebar, &loom_plugin_rightbar,
    &loom_plugin_models, &loom_plugin_conversation, &loom_plugin_composer,
    &loom_plugin_sources, &loom_plugin_plan, &loom_plugin_files, &loom_plugin_suggestions,
    &loom_plugin_llm, &loom_plugin_llm_config, &loom_plugin_mock_llm, &loom_plugin_devtools,
};
enum { LOOM_BUNDLE_COUNT = (int)(sizeof loom_bundle / sizeof *loom_bundle) };

/* cordis.patch.yml, in C. A line per plugin to turn off by default; the
 * plugin manager switches it back on at runtime. -1 leaves a plugin alone. */
static const loom_patch loom_patches[] = {
    { "suggestions", 1 },          /* off by default: this is the patch doing its job */
};
enum { LOOM_PATCH_COUNT = (int)(sizeof loom_patches / sizeof *loom_patches) };

/* ---- the state, and the accessors a test needs ---- */

static loom_kernel g_kernel;
static loom_app g_loom = {
    .started = -1,
    .files = { "quarterly-report.pdf", "metrics.csv" },
    .file_count = 2,
    .removed = -1,
    .draft = "Now compare these numbers with last quarter.",
    .aside_open = true,
    .aside_ratio = 0.72f,
};

loom_kernel *loom_app_kernel(void) { return &g_kernel; }
loom_app *loom_app_state(void) { return &g_loom; }

/* ---- the frame ---- */

void loom_frame(cui_ctx *ui, void *user) {
    loom_app *app = user;
    float vw = cui_viewport_size(ui).x;
    /* The CJK face is loaded the first time this window draws, and remembered
     * for the next frames and the next window. Until it is there, characters
     * the embedded fonts do not cover draw as nothing at all, so this cannot
     * wait for a menu or a setting. */
    loom_fonts_install(ui);
    app->narrow = vw < 760;
    if (!app->narrow) app->drawer = false;
    /* A window with room for both sidebars opens with both; a narrow one opens
     * on the conversation, and the panel is one click away in its corner. */
    if (!app->aside_seeded) {
        app->aside_open = vw >= 1180.0f;
        app->aside_seeded = true;
    }
    loom_sync(&g_kernel, app);
    loom_draw_slot(ui, &g_kernel, LOOM_SLOT_ROOT);
}

/* The lock must exist before any plugin is applied or any thread touches the
 * engine, so this is the first thing that happens. A test calls it too, which
 * is why it is its own function and not the first lines of main. */
void loom_init(void) {
#ifdef _WIN32
    InitializeCriticalSection(&g_engine.lock);
    g_engine.lock_ready = true;
#endif
    loom_llm_config_load();
    loom_kernel_configure(&g_kernel, loom_bundle, LOOM_BUNDLE_COUNT, loom_patches, LOOM_PATCH_COUNT);
}

