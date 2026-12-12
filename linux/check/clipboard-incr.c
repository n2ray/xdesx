// Run under timeout after clipboard-check.sh has verified lorie's 2 MiB selection.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static Display *d;
static Window w;
static Atom clip, prop, text, incr, targets;

static void fail(const char *reason) {
    fprintf(stderr, "INCR: %s\n", reason);
    exit(1);
}

static Atom inspect(void) {
    Atom type;
    int format;
    unsigned long count, left;
    unsigned char *data = NULL;
    if (XGetWindowProperty(d, w, prop, 0, 1, False, AnyPropertyType,
                           &type, &format, &count, &left, &data) != Success)
        fail("cannot read property");
    if (type == incr && (format != 32 || count != 1 || left || *(unsigned long *)data != 2097152))
        fail("unexpected INCR announcement");
    if (type == text && (format != 8 || !count))
        fail("expected a nonempty first chunk");
    XFree(data);
    return type;
}

static void request(Atom target, Atom expected) {
    XConvertSelection(d, clip, target, prop, w, CurrentTime);
    XEvent event;
    XNextEvent(d, &event);
    if (event.type != SelectionNotify || event.xselection.requestor != w ||
        event.xselection.selection != clip || event.xselection.target != target ||
        event.xselection.property != prop || inspect() != expected)
        fail("unexpected selection reply");
}

// lorie queues the next chunk on deletion. One immediate round trip can be too early.
static void acknowledge(int expect_chunk, const char *reason) {
    XDeleteProperty(d, w, prop);
    for (int i = 0; i < 50; i++) {
        usleep(20000);
        Atom type = inspect();
        if (type == None) continue;
        if (expect_chunk && type == text) return;
        fail(reason);
    }
    if (expect_chunk) fail(reason);
}

int main(void) {
    d = XOpenDisplay(NULL);
    if (!d) return 2;
    w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
    clip = XInternAtom(d, "CLIPBOARD", False);
    prop = XInternAtom(d, "_XDESK_TEST_INCR", False);
    text = XInternAtom(d, "UTF8_STRING", False);
    incr = XInternAtom(d, "INCR", False);
    targets = XInternAtom(d, "TARGETS", False);

    request(text, incr);
    acknowledge(1, "prompt acknowledgement did not produce a chunk");
    request(text, incr);
    request(targets, XA_ATOM);
    acknowledge(0, "old chunk after TARGETS reused the property");
    request(text, incr);
    sleep(11);
    if (inspect() != incr) fail("offer changed before acknowledgement");
    acknowledge(0, "old chunk after initial offer expired");
    request(text, incr);
    acknowledge(1, "fresh paste failed after expiry");
    XCloseDisplay(d);
    return 0;
}
