/* The application: what the window is, and the frame callback the platform
 * calls. Everything above this is the composition; everything below it is the
 * plugin tree. */
#ifndef LOOM_APP_H
#define LOOM_APP_H

#include "core/chat.h"
#include "core/kernel.h"

#include <cui/cui.h>

/* The lock, the config file and the bundle: call once, before the first frame. */
void loom_init(void);

/* One frame: rebuild the composition if something changed, then draw it. */
void loom_frame(cui_ctx *ui, void *user);

/* The two things a test drives without a window: the state a plugin writes and
 * the kernel that holds the composition. */
loom_app *loom_app_state(void);
loom_kernel *loom_app_kernel(void);

#endif /* LOOM_APP_H */
