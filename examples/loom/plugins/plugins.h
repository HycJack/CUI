/* plugins: the modules the composition is made of.
 *
 * One descriptor per file, exported so the composition root can list them in
 * insert order. A plugin that is not in this header is not in the program: the
 * build, not a registry, is what decides the set.
 *
 * The bundle, in apply order (the shell first, because it owns the frame):
 *
 *   shell         the frame: three columns, the slots, the overlays
 *   topbar        the conversation's name, the plugin manager, the settings
 *   sidebar       the left column, chat search, the usage seat, the account
 *   rightbar      the docked column on the right: strip, panes, guide
 *   models        the model chip, the context meter, share
 *   conversation  the messages, and what a reply looks like as it arrives
 *   composer      the draft, the attachments, the send
 *   sources       a pane of the right column: what the answer cited
 *   plan          a pane of the right column: the turn's steps
 *   files         a pane of the right column: what this chat read
 *   suggestions   a pane of the right column: openers to try
 *   llm           the real model, over HTTP
 *   llm-config    the model settings dialog, with a test
 *   mock-llm      the scripted answer, when no key is configured
 *   devtools      the plugin manager, which is itself a plugin
 */
#ifndef LOOM_PLUGINS_H
#define LOOM_PLUGINS_H

#include "core/kernel.h"

extern const loom_plugin loom_plugin_shell;
extern const loom_plugin loom_plugin_topbar;
extern const loom_plugin loom_plugin_sidebar;
extern const loom_plugin loom_plugin_rightbar;
extern const loom_plugin loom_plugin_models;
extern const loom_plugin loom_plugin_conversation;
extern const loom_plugin loom_plugin_composer;
extern const loom_plugin loom_plugin_sources;
extern const loom_plugin loom_plugin_plan;
extern const loom_plugin loom_plugin_files;
extern const loom_plugin loom_plugin_suggestions;
extern const loom_plugin loom_plugin_llm;
extern const loom_plugin loom_plugin_llm_config;
extern const loom_plugin loom_plugin_mock_llm;
extern const loom_plugin loom_plugin_devtools;

#endif /* LOOM_PLUGINS_H */
