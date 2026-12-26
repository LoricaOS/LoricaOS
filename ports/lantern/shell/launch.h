#ifndef LANTERN_LAUNCH_H
#define LANTERN_LAUNCH_H

#include "../view/frame.h"

/* The supervised shell waits until the renderer exits. A process that
 * publishes pixels and then crashes must not be counted as a clean run. */
#define READY_PATH LANTERN_RUNTIME "/lantern.ready"

#endif
