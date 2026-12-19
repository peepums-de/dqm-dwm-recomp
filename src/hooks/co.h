// A second stack for the converted C (12-18: running the port on C). A C call that waits across a
// frame (PrintTextUntilDone's button, a serial answer) runs on it and hands back to the host loop at
// each frame's end, so the host can read the buttons, draw and play sound; the next frame resumes it.
// Windows: fibers. arm64 (Android): a small context switch. Elsewhere co_ok() is false and the C runs
// on the host's stack as before.
#ifndef DWM_CO_H
#define DWM_CO_H
#include <stdbool.h>

bool co_ok(void);
// the C stack, made once: it runs fn, which must never return (it loops, switching back each time)
bool co_start(void (*fn)(void));
void co_to_c(void);        // from the host's stack to the C's
void co_to_host(void);     // from the C's stack back to the host's
void co_reset(void);       // drop whatever the C stack held; fn starts over at the next co_to_c

#endif
