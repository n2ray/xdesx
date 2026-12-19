/*
 * libX11.so.6 in front of the distribution's: XCloseDisplay() must not hang when input arrives while it runs.
 *
 * libX11 lets every extension library forget the display and then syncs once more. An extension event read by that
 * sync makes its library register the display again (libXi for a moving mouse: XInputWireToCookie, XInput_find_display,
 * XQueryExtension), which takes the display lock the sync holds: the thread waits for itself for ever. Steam ended like
 * this, and the process left behind took every later start of Steam for itself. libX11 1.8.13 and libXi 1.8.2 have it,
 * and so has their master of December 2026.
 *
 * The close throws pending events away, so from here on nobody gets to decode them. Everything else is the
 * distribution's own libX11, loaded underneath by an absolute NEEDED entry (as linux/hwvideo/libdrm-compat.c does).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <X11/Xlibint.h>

int XCloseDisplay(Display *dpy) {
    int (*next)(Display *);
    *(void **) &next = dlsym(RTLD_NEXT, "XCloseDisplay");
    if (!next)
        abort();
    for (int i = LASTEvent; i < 128; i++)
        XESetWireToEvent(dpy, i, NULL);
    for (int i = 128; i < 256; i++)
        XESetWireToEventCookie(dpy, i, NULL);
    return next(dpy);
}
