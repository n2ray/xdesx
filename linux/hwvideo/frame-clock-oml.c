// frame-clock-oml.c - the X server's vsync clock as a GLX client sees it, for frame-clock.sh.
//
//   cc -O2 -o ~/cbt/oml-probe ~/cbt/frame-clock-oml.c -lX11 -ldl   (frame-clock.sh does this)
//   DISPLAY=:19 ~/cbt/oml-probe 100
//
// glXGetSyncValuesOML is the call Chromium's SyncControlVSyncProvider makes to build Chrome's frame timebase:
// it round-trips through Present's NotifyMSC, which this server answers at its next tick, so a hundred reads
// are a hundred real vblank intervals. What this prints is (a) whether the counter advances at the rate the
// X screen says it does, (b) whether a read that sees the same MSC can see a different UST - which is what a
// client's timebase cannot survive, and (c) what glXGetMscRateOML says the rate is, if the client can ask.
//
// No GL headers: the phone has the libraries, not the -dev packages, so the five entry points are fetched
// through glXGetProcAddressARB and the few constants below are the protocol's own values from glx.h.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

typedef XID GLXDrawable;
typedef struct __GLXcontextRec *GLXContext;

// glx.h: GLX_RGBA 4, GLX_DOUBLEBUFFER 5, GLX_RED_SIZE 8, GLX_GREEN_SIZE 9, GLX_BLUE_SIZE 10
enum { ATTR_RGBA = 4, ATTR_DOUBLEBUFFER = 5, ATTR_RED_SIZE = 8, ATTR_GREEN_SIZE = 9, ATTR_BLUE_SIZE = 10 };

static struct {
    void *(*get_proc)(const unsigned char *);
    XVisualInfo *(*choose_visual)(Display *, int, int *);
    GLXContext (*create_context)(Display *, XVisualInfo *, GLXContext, Bool);
    Bool (*make_current)(Display *, GLXDrawable, GLXContext);
    void (*destroy_context)(Display *, GLXContext);
    Bool (*sync_values)(Display *, GLXDrawable, int64_t *, int64_t *, int64_t *);
    Bool (*msc_rate)(Display *, GLXDrawable, int32_t *, int32_t *);
} glx;

static void *required(const char *name) {
    void *entry = glx.get_proc((const unsigned char *) name);
    if (!entry) {
        fprintf(stderr, "oml-probe: this GLX has no %s\n", name);
        exit(2);
    }
    return entry;
}

// Through glXGetProcAddress, which is how a client asks for OML_sync_control: NULL means the client was not
// offered the extension, which is itself an answer.
static void *optional(const char *name) {
    return glx.get_proc((const unsigned char *) name);
}

int main(int argc, char **argv) {
    int reads_wanted = argc > 1 ? atoi(argv[1]) : 100;
    Display *dpy;
    void *lib;
    int screen, attrs[] = { ATTR_RGBA, ATTR_DOUBLEBUFFER, ATTR_RED_SIZE, 8,
                            ATTR_GREEN_SIZE, 8, ATTR_BLUE_SIZE, 8, None };
    XVisualInfo *visual;
    XSetWindowAttributes attrs_window;
    Window window;
    GLXContext context;
    int64_t last_ust = 0, last_msc = 0;
    unsigned long long reads = 0, repeats = 0, repeat_moved = 0, advances = 0, sum = 0, least = ~0ull, most = 0;

    if (!(dpy = XOpenDisplay(NULL))) {
        fprintf(stderr, "oml-probe: cannot open a display (run it in the desktop's terminal)\n");
        return 1;
    }
    if (!(lib = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL))) {
        fprintf(stderr, "oml-probe: %s\n", dlerror());
        return 1;
    }
    *(void **) &glx.get_proc = dlsym(lib, "glXGetProcAddressARB");
    if (!glx.get_proc)
        *(void **) &glx.get_proc = dlsym(lib, "glXGetProcAddress");
    if (!glx.get_proc) {
        fprintf(stderr, "oml-probe: libGL.so.1 has no glXGetProcAddress\n");
        return 1;
    }
    *(void **) &glx.choose_visual = required("glXChooseVisual");
    *(void **) &glx.create_context = required("glXCreateContext");
    *(void **) &glx.make_current = required("glXMakeCurrent");
    *(void **) &glx.destroy_context = required("glXDestroyContext");
    *(void **) &glx.sync_values = optional("glXGetSyncValuesOML");
    *(void **) &glx.msc_rate = optional("glXGetMscRateOML");

    screen = DefaultScreen(dpy);
    if (!glx.sync_values) {
        printf("oml-probe: the client was not offered GLX_OML_sync_control (no glXGetSyncValuesOML): Chrome's "
               "timebase has nothing to read here\n");
        return 1;
    }
    if (!(visual = glx.choose_visual(dpy, screen, attrs))) {
        printf("oml-probe: no GLX visual for a double-buffered RGBA window\n");
        return 1;
    }
    attrs_window.colormap = XCreateColormap(dpy, RootWindow(dpy, screen), visual->visual, AllocNone);
    attrs_window.event_mask = 0;
    window = XCreateWindow(dpy, RootWindow(dpy, screen), 0, 0, 32, 32, 0, visual->depth, InputOutput,
                           visual->visual, CWColormap, &attrs_window);
    if (!(context = glx.create_context(dpy, visual, NULL, True)) || !glx.make_current(dpy, window, context)) {
        printf("oml-probe: no GL context on that window\n");
        return 1;
    }

    printf("oml-probe: %s, screen %d, %d reads\n", ServerVendor(dpy), screen, reads_wanted);
    for (int i = 0; i < reads_wanted; i++) {
        int64_t ust = 0, msc = 0, sbc = 0;
        if (!glx.sync_values(dpy, window, &ust, &msc, &sbc)) {
            printf("oml-probe: read %d refused\n", i);
            break;
        }
        reads++;
        if (i < 4 || i == reads_wanted - 1)
            printf("  read %3d: ust %lld us, msc %lld, sbc %lld\n", i, (long long) ust, (long long) msc,
                   (long long) sbc);
        if (last_msc) {
            if (msc == last_msc) {
                repeats++;
                // One UST per MSC is the whole contract: the same counter must not come with a moving time.
                if (ust != last_ust)
                    repeat_moved++;
            } else if (msc > last_msc && ust >= last_ust) {
                unsigned long long per = (unsigned long long) ((ust - last_ust) / (msc - last_msc));
                advances++;
                sum += per;
                if (per < least)
                    least = per;
                if (per > most)
                    most = per;
            }
        }
        last_ust = ust;
        last_msc = msc;
    }

    if (advances)
        printf("interval: %llu/%llu/%llu us (mean/min/max) over %llu MSC advances -> %.3f Hz\n",
               sum / advances, least, most, advances, 1e6 * (double) advances / (double) sum);
    else
        printf("interval: no MSC advance in %llu reads (the counter is not running)\n", reads);
    printf("same MSC, different UST: %llu of %llu repeats - must be 0\n", repeat_moved, repeats);

    {
        int32_t numerator = 0, denominator = 0;
        if (glx.msc_rate && glx.msc_rate(dpy, window, &numerator, &denominator) && denominator && numerator)
            printf("glXGetMscRateOML: %d/%d = %.3f Hz -> %llu us\n", numerator, denominator,
                   (double) numerator / denominator, (unsigned long long) (1000000ull * denominator / numerator));
        else
            printf("glXGetMscRateOML: no answer (the client falls back to the RandR mode's rate)\n");
    }

    glx.make_current(dpy, None, NULL);
    glx.destroy_context(dpy, context);
    XDestroyWindow(dpy, window);
    XCloseDisplay(dpy);
    return 0;
}
