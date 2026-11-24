# Loom

A chat window with no interface written into the application: every piece on
screen is a plugin.

The title bar, the left column, the model chip, the conversation, the composer,
the right sidebar and its panes, the settings dialog, the plugin manager itself:
each is one file that declares a descriptor and registers into a kernel. The
kernel owns the frame, the service graph and the request waterfall, and knows no
plugin by name. That is the whole idea, and the reason the program is a project
rather than a file.

The design follows [DeepSeek Harness](https://github.com/deepseek-ai) and the
[Cordis](https://github.com/shigma/cordis) plugin tree it is built on: a bundle
in insert order, a patch table for the modules that ship off, service injection
by name, a waterfall a request walks down, and a manager that switches any module
off while the window runs.

The same program also exists as `examples/assistant_plugins.c` in the CUI
repository, one 2,700 line file. This project is that file split by concern, and
the two render the same frames — which is how the split was checked.

![The window, answering from the scripted responder](screenshots/app.png)

![The plugin manager: one row per descriptor, live switches](screenshots/plugins.png)

## Build

On its own, against a CUI checkout (`-DCUI_DIR` defaults to `../CUI`):

```sh
cmake -S . -B build -DCUI_DIR=/path/to/CUI -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
./build/loom
```

As part of the CUI repository, where the examples already know the library:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8
./build/examples/loom/loom
```

With a compiler and a CUI build already there, nothing else — the include root is
the directory this file is in, so a file says `core/kernel.h` and means it:

```sh
cc -O1 -I . *.c core/*.c infra/*.c plugins/*.c <cui>/build/libcui.a -lwinhttp -lm -o loom
```

Windows: link `user32, gdi32, opengl32, shell32, imm32, dwmapi, comdlg32, ole32`
as CUI's `cmake/CuiApp.cmake` does, and `winhttp` for the model.

## Chinese, and every other script

CUI embeds Latin faces and nothing else. A character a face does not cover has
**zero advance**: the text is not drawn as an empty box, it draws as nothing at
all, which reads like "the field is broken" rather than "the font is missing".
Typing 中文 into a composer adds the right bytes (that is CUI's text field, and
it is UTF-8 end to end) and shows nothing but the space and the ASCII after it.

`infra/fonts.c` borrows a face from the system for exactly that reason and
registers it as a fallback for the four text roles, so a missing glyph is looked
up in it instead of drawing nothing:

| | |
|---|---|
| Windows | `msyh.ttc`, `msyhl.ttc`, `Deng.ttf`, `simhei.ttf`, `simsun.ttc` under `%WINDIR%\Fonts` |
| macOS | `PingFang.ttc`, `Hiragino Sans GB.ttc`, `Arial Unicode.ttf` |
| elsewhere | `NotoSansCJK-Regular.ttc`, `NotoSansCJKsc-Regular.otf`, `wqy-microhei.ttc`, `uming.ttc` |

The first one stb can read wins; a `.ttc` collection works because the loader
takes face 0. `loom_frame` calls it every frame and it returns on a pointer
compare after the first, per `cui_ctx` — the fallback belongs to one context,
not to the process, so a second window (or a test harness's second context) gets
its own. If a script still draws nothing, the Plugins dialog's first page names
the face it found.

Streaming has one more edge: a piece on the wire can cut a multi byte character
in half. The engine keeps the bytes, and `llm` hands the renderer only the
longest complete prefix (`loom_utf8_complete_len`), so a half character waits one
frame instead of drawing a replacement mark.

## Layout

| Where | What |
|---|---|
| `main.c` | The app descriptor and the frame callback, and nothing else |
| `app.c`, `app.h` | The composition root: the bundle, the patch table, the app state |
| `core/kernel.h` | The whole plugin system as a plugin sees it: slots, hooks, the descriptor, four register calls |
| `core/kernel.c` | Instances, the service graph, the waterfall, drawing one region |
| `core/chat.h` | The chat service: app state, a turn, a reply, a tool event |
| `core/content.h`, `core/content.c` | The demo's words, in one place, so several plugins agree |
| `infra/json.h`, `.c` | Enough JSON to read a streamed completion and write a config file |
| `infra/config.h`, `.c` | The model profile: defaults, the file, the environment |
| `infra/session.h`, `.c` | The engine and everything that outlives one request |
| `infra/fonts.h`, `.c` | The system face borrowed for the glyphs the embedded ones lack |
| `infra/stream.h`, `.c` | One request on the wire: the body, the SSE parse, the transport |
| `infra/worker.h`, `.c` | The thread that owns a request, including its tool rounds |
| `infra/tools.h`, `.c` | What the model may call on this machine |
| `infra/platform.h` | The two systems' include order, in one place |
| `plugins/*.c` | One file per module, one descriptor each |
| `plugins/plugins.h` | The descriptors the composition root lists |

Fifteen plugins, in apply order: `shell` (the frame and the regions), `topbar`,
`sidebar`, `rightbar`, `models`, `conversation`, `composer`, `sources`, `plan`,
`files`, `suggestions`, `llm`, `llm-config`, `mock-llm`, `devtools`. `shell` is
pinned: it is the frame, and a manager that could remove it would leave nothing
to click in. `suggestions` ships off, the way a patch file would ship it.

![The aside set to fullscreen: the pane strip is its top edge](screenshots/aside.png)

## The seam

A plugin is a descriptor — a name, the services it injects, the services it
provides, a line of description for the manager, an optional system prompt
section, and an `apply` that registers whatever it draws and answers:

```c
/* plugins/wordcount.c */
#include "core/chat.h"
#include "core/kernel.h"

static void wordcount_draw(cui_ctx *ui, loom_ctx *c) {
    loom_app *app = c->k->app;
    int words = 0;
    for (const char *p = app->draft; *p; p++) words += *p == ' ';
    cui_text(ui, words ? "Draft has words" : "Empty draft", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
}

static void wordcount_apply(loom_ctx *c) {
    loom_add_draw(c, LOOM_SLOT_CHAT_FOOT, 10, wordcount_draw);
}

const loom_plugin loom_plugin_wordcount = {
    .id = "wordcount", .inject = "ui chat",
    .description = "How long the draft is.",
    .apply = wordcount_apply,
};
```

Then three lines: `extern` it in `plugins/plugins.h`, point the `loom_bundle`
array in `app.c` at it, add the file to `CMakeLists.txt`. It now has a row in the
plugin manager, a switch that turns it off, and a place in the frame.

- **Regions** (`loom_slot`): `TOPBAR`, `SIDEBAR`, `CHAT_HEAD`, `CHAT_TOOLS`,
  `CHAT_BODY`, `CHAT_FOOT`, `ASIDE`, `OVERLAY`, and `ROOT` for the shell itself.
  `loom_slot_any` lets the shell give a region room only if something draws
  there, which is why turning `rightbar` off removes the column instead of
  leaving a gap.
- **Waterfall** (`loom_hook`): `PRE_SEND` may rewrite or refuse the draft,
  `SEND` runs once the question is in the transcript, `GENERATE` fills the reply
  — that one is the model seam — and `AFTER` runs once the answer is on screen.
- **Injection**: a plugin names services in `inject`; the kernel applies them in
  insert order and marks a plugin `pending` while one of its services is missing.
  `llm` and `mock-llm` both inject `generate` and neither names the other.
- **Patches** (`loom_patch`): the table in `app.c` says which plugins start off.
  It is `cordis.patch.yml` in C, and it lives in the composition root so the
  kernel never learns a plugin name.

## The model

`llm` streams an OpenAI compatible endpoint over WinHTTP on a worker thread:
token by token text, reasoning, the tool calls plugins registered (`calculator`,
`clock`), up to four rounds, usage that feeds the context meter, cancel, and an
error card that names the cause. The engine and its buffers live in
`infra/session.c` at file scope, so a rebuild of the composition cannot lose a
request in flight; the frame reads copies under a lock.

The profile is `%APPDATA%\Loom\llm.json` (`$HOME/.config/loom/llm.json`
elsewhere), written by the settings dialog (`Ctrl+,`): base URL, model, key,
temperature, max tokens. `MAAS_API_KEY` is read when the field is empty. The key
never enters the repository, and the dialog has a **Test** button that proves a
setting before you close it.

Without a key, `mock-llm` answers instead — a scripted stream with one tool call
and citations — so the example runs offline and a screenshot is reproducible.
Both responders sit behind the same `generate` hook, which is the point.

## What to read first

`main.c` (54 lines, the whole app), then `app.c` (the bundle and the frame),
then `core/kernel.h` (the seam), then one plugin top to bottom — `sources.c` at
54 lines is the shortest that draws a pane. `infra/worker.c` and
`infra/stream.c` are only interesting once the seams are clear.

`AGENTS.md` beside this file is the guide for working in here: where code goes,
what must not break, and how to check a change without a window.
