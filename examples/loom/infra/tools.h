/* tools: the ones that run on this machine.
 *
 * The model asks by name; the provider plugin runs what it asked for and hands
 * the result back as the next message. A tool answers with JSON, and an error
 * is JSON too, so the card can show a refusal as a refusal. */
#ifndef LOOM_TOOLS_H
#define LOOM_TOOLS_H

#include <stdbool.h>

/* Runs one call. A name nobody registered answers with an error, not silence,
 * so the model can correct itself. */
void loom_run_tool(const char *name, const char *args, char *out, int cap);

#endif /* LOOM_TOOLS_H */
