/* Closes a display while the mouse moves, at the one moment that matters: after libXi's close hook. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xlibint.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
static Display *mover; static int moving;
static int hook(Display *d, XExtCodes *c) {
    (void) c;
    if (moving) { XTestFakeRelativeMotionEvent(mover, 3, 3, 0); XSync(mover, False); }
    XNoOp(d);
    return 0;
}
int main(int argc, char **argv) {
    moving = argc > 1 && !strcmp(argv[1], "moving");
    XInitThreads();
    mover = XOpenDisplay(NULL); Display *d = XOpenDisplay(NULL);
    if (!mover || !d) return 2;
    /* Added before libXi's, so it is called after it (newest first). */
    XESetCloseDisplay(d, XAddExtension(d)->extension, hook);
    int op, ev, err, maj = 2, min = 2;
    if (!XQueryExtension(d, "XInputExtension", &op, &ev, &err) || XIQueryVersion(d, &maj, &min)) return 3;
    unsigned char m[XIMaskLen(XI_LASTEVENT)] = {0}; XISetMask(m, XI_RawMotion);
    XIEventMask em = {XIAllMasterDevices, sizeof m, m};
    XISelectEvents(d, DefaultRootWindow(d), &em, 1); XSync(d, False);
    /* Before the close, events must still arrive decoded. */
    XTestFakeRelativeMotionEvent(mover, 5, 5, 0); XSync(mover, False);
    XEvent e; XNextEvent(d, &e);
    if (e.type != GenericEvent || e.xcookie.extension != op || !XGetEventData(d, &e.xcookie) || e.xcookie.evtype != XI_RawMotion) return 4;
    XFreeEventData(d, &e.xcookie);
    XCloseDisplay(d); XCloseDisplay(mover);
    puts("closed"); return 0;
}
