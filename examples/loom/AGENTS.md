# Loom: guide for AI agents

Loom is a C99 example app on top of CUI: a chat window whose every part is a
plugin. Read `README.md` first — it has the layout, the seam and the build — and
then, in this order, `main.c`, `app.c`, `core/kernel.h`, one plugin file from top
to bottom. That is the whole architecture; nothing else is hidden.

The parent repository's `CLAUDE.md` still applies: theme tokens instead of raw
colors, comments that say why, a `CHANGELOG.md` line for every visible change,
and no secrets anywhere.

## Where code goes

| You are adding | It goes |
|---|---|
| Something on screen that can be switched off | A new `plugins/<name>.c` with one descriptor |
| A region on screen | A `loom_slot` value in `core/kernel.h`, and the shell draws it |
| A service for other plugins | `provides` in the descriptor plus an accessor in `core/chat.h` |
| Anything that is not UI (file, network, thread, parse) | `infra/` |
| A word the demo says | `core/content.c`, never inside a draw function |
| A field in the model profile | `infra/config.h` and both `_load` and `_save` in `infra/config.c` |
| A knob on the plugin system | `core/kernel.h`; the implementation stays in `core/kernel.c` |

A plugin that draws something also owns the state it draws from, allocated by
the kernel from `state_size`. State that outlives a request (the transcript, the
request itself) belongs to `infra/session.c`, not to a plugin.

## Rules

- **One descriptor per plugin file, exported, nothing else exported.** Everything
  else in the file is `static`. The descriptor is `const loom_plugin
  loom_plugin_<id>`, declared in `plugins/plugins.h` and listed in the
  `loom_bundle` array in `app.c`.
- **The kernel never names a plugin.** It is handed the bundle and the patch
  table once, by `loom_kernel_configure`. A plugin name in `core/` is a bug: the
  composition root is the only file allowed to know one.
- **Plugins do not include `plugins/plugins.h`, and never each other's code.**
  They talk through the kernel — a slot, a hook, a service in `inject`. If two
  plugins need the same thing, it is a service or it is in `core/content.c`.
- **Nothing reachable from the worker thread touches `cui_*`.** The message loop
  and the frame are on the main thread; the request is on its own thread and
  writes the engine under `loom_lock`. The renderer draws copies.
- **Names are unique across the whole program**, statics included, and none is a
  word the Windows SDK defines as a macro (`tests/windows_sdk_words.h` in the
  parent repository) — CUI's amalgamation compiles all of this as one file.
  Everything here starts with `loom_` / `LOOM_` for that reason.
- **The limits are real.** `LOOM_MAX_PLUGINS`, `LOOM_MAX_DRAWS`, `LOOM_MAX_HOOKS`,
  `LOOM_MAX_TOOLS`, `LOOM_MAX_PROMPTS`, `LOOM_MAX_TABS`. A sixteenth plugin is a
  compile time decision in `core/kernel.h`, not a silent overflow.
- **The key is not in the repository.** It lives in the user's profile
  (`%APPDATA%\Loom\llm.json`) or in `MAAS_API_KEY`. Do not print this machine's
  profile into a log, a test, a screenshot or a commit.
- **Keep content and rendering apart**: `plugins/<name>.c` draws, `core/content.c`
  holds the words and the sample data, `infra/` holds the machinery.
- **Text is UTF-8 and the embedded faces are Latin only.** A glyph the face does
  not cover has zero advance, so a missing script draws as *nothing* — not as a
  box. `infra/fonts.c` is what makes other scripts appear, and every `cui_ctx`
  needs its own call. Do not hard-code a font path in drawing code, and never
  hand the renderer a buffer whose tail may be half a character: ask
  `loom_utf8_complete_len` first, the way `plugins/llm.c` does.

## Build and check

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build -j8   # from the repository root
```

Straight compiler, no build system (the whole of Loom, CUI from its objects):

```sh
cc -O1 -I include -I src -I examples/loom \
   examples/loom/*.c examples/loom/core/*.c examples/loom/infra/*.c examples/loom/plugins/*.c \
   <cui objects or build/libcui.a> -lwinhttp -lm -o loom
```

There must be **zero** warnings with `-Wall -Wextra -Wno-unused-parameter
-Wno-missing-field-initializers -Wno-sign-compare`. Everything as one target
means a warning is a claim about this code, not about the library.

**Verify without a window.** The frame is a pure function of `loom_app` and the
engine, so a program can render it offscreen and read the pixels:

```c
cui_sw_renderer *sw = cui_sw_create();
cui_ctx *ui = cui_create(&(cui_ctx_desc){ .renderer = cui_sw_iface(sw),
                                          .theme = CUI_THEME_DARK, .accent = CUI_ACCENT_NEUTRAL });
cui_set_viewport(ui, 1440, 900, 1.0f);
for (int f = 0; f < 40; f++) {                 /* long enough for the animations to settle */
    cui_begin_frame(ui, 1.0f / 60.0f);
    if (f == 2) loom_send(ui, loom_app_kernel());  /* or click: move, press, release, a frame apart */
    loom_frame(ui, loom_app_state());
    cui_end_frame(ui);
}
const cui_draw_data *dd = cui_get_draw_data(ui);
cui_sw_render(sw, dd, px, w, h, w * 4, CUI_SW_RGBA);
cui_write_png("shot.png", px, w, h, w * 4);
```

Link that harness against every source except `main.c` and drive only the public
API (`app.h`, `core/kernel.h`, `infra/session.h`, `infra/config.h`). Take a
snapshot of the kernel and the app state right after `loom_init()` and restore it
between shots, so each shot starts from the same composition instead of the
previous shot's leftovers. A behaviour claim without a rendered image, a build
log or a printed engine state is a guess.

## What must keep working

Any change has to leave these true — they are the demo:

- Without a key: no `live` badge, three demo models in the composer's picker,
  `mock-llm` answers with a tool call and citations.
- With a key: the chip names the configured model and only it, `llm` streams, the
  tool card shows each round, usage feeds the context meter, cancel stops it.
- `mock-llm` off: the conversation says "No responder plugin is enabled."
- `sidebar` off: the left column is gone. `rightbar` off: the aside is empty, not
  a gap. `suggestions` starts off (the patch table) and switches on live.
- Narrow window (< 760): the sidebar becomes a drawer, the aside is a fullscreen
  panel below 768.
- Two questions in a row: the second request carries the first answer.
- Chinese typed into the composer shows as it is typed, and Chinese in a streamed
  answer shows while it arrives — including a piece that ends in the middle of a
  character, which must hold back one frame rather than draw a mark.

## Style

Comments say why, not what. A file opens with one line naming it, then the
reason it exists. Prefer an existing CUI component over drawing something,
`cui_column` / `cui_row` over manual coordinates, and a theme token over a
literal color. When a draw function grows past a screen, split it by phase
(input, build, paint) and keep the shared values in one struct at the top — the
pattern `plugins/rightbar.c` and `plugins/conversation.c` follow.
