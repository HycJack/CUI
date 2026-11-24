/* worker: the thread that owns the request.
 *
 * One request at a time, on its own thread: the frame keeps drawing while the
 * answer arrives, and the engine above the window is what carries state across
 * the boundary. Cancel only sets a flag; the thread notices between tokens. */
#ifndef LOOM_WORKER_H
#define LOOM_WORKER_H

#include "core/kernel.h"

#include <stdbool.h>

/* Builds the request from the conversation and starts the thread. False when
 * there is no key, a request is already running, or the thread cannot start. */
bool loom_llm_start(loom_kernel *k, double now);

void loom_llm_cancel(void);

#endif /* LOOM_WORKER_H */
