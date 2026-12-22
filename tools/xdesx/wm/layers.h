#ifndef XDESX_WM_LAYERS_H
#define XDESX_WM_LAYERS_H

#include <X11/Xlib.h>
#include <stdbool.h>

/* The caller owns root SubstructureNotify and PropertyChange selection.
 * All calls run on the WM event thread. Startup failure closes the connection. */
typedef struct Layers Layers;
Layers *layers_start(Display *display, Window owner, bool (*is_desktop)(Window));
/* Returns NULL after yielding composite ownership, leaving the WM running. */
Layers *layers_event(Layers *scene, XEvent *event);
void layers_wait(Layers *scene);
void layers_present(Layers *scene);

#endif
