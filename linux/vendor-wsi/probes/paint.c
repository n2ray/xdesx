/* paint - did the game put its title screen on screen?
 *
 * A window grab rather than a present count: DXVK's log at info level says a swapchain exists but not how many
 * frames reached the X server, and "the game is alive" without a painted window is not a pass. The game's own
 * window is found by _NET_WM_PID (or by name when a pid is not known) and sampled on a 64x64 grid.
 *
 *   paint --pid 31209 --wait 20        the largest window that pid owns, waiting up to 20 s for it
 *   paint --name Townscaper            by WM_NAME when the pid is not known
 *   paint --all                        every viewable window, one line each (what a run actually shows)
 *
 * One line per window; exit 0 when something was sampled. Built on the phone with gcc 15.2 -Wall -Wextra.
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static Display *dpy;
static int want_all;
static pid_t want_pid;
static const char *want_name;

struct pick {
    Window w;
    unsigned long area;
    pid_t pid;
    char name[128];
};

static struct pick chosen;

static pid_t window_pid(Window w) {
    Atom a = XInternAtom(dpy, "_NET_WM_PID", False), t;
    int f;
    unsigned long n, rest;
    unsigned char *p = NULL;
    pid_t pid = 0;
    if (XGetWindowProperty(dpy, w, a, 0, 1, False, XA_CARDINAL, &t, &f, &n, &rest, &p) == Success && p) {
        if (n == 1) pid = (pid_t) * (unsigned long *)p;
        XFree(p);
    }
    return pid;
}

static void scan(Window w, int depth) {
    Window root, parent, *kids = NULL;
    unsigned n = 0;
    if (depth > 8 || !XQueryTree(dpy, w, &root, &parent, &kids, &n)) return;
    for (unsigned i = 0; i < n; i++) {
        XWindowAttributes a;
        if (XGetWindowAttributes(dpy, kids[i], &a) && a.map_state == IsViewable && a.width > 8 &&
            a.height > 8) {
            struct pick p = {.w = kids[i],
                             .area = (unsigned long)a.width * a.height,
                             .pid = window_pid(kids[i])};
            char *nm = NULL;
            if (XFetchName(dpy, kids[i], &nm) && nm) {
                snprintf(p.name, sizeof p.name, "%s", nm);
                XFree(nm);
            }
            if ((!want_pid || p.pid == want_pid) && (!want_name || strstr(p.name, want_name))) {
                if (want_all)
                    printf("window 0x%lx pid=%d area=%lu size=%ux%u name=\"%s\"\n", (unsigned long)p.w,
                           (int)p.pid, p.area, a.width, a.height, p.name);
                if (p.area >= chosen.area) chosen = p;
            }
        }
        scan(kids[i], depth + 1);
    }
    if (kids) XFree(kids);
}

/* Sample a 64x64 grid: how much of it is not black, how many distinct coarse colours, and the mean colour. */
static int sample(struct pick p) {
    XWindowAttributes a;
    if (!XGetWindowAttributes(dpy, p.w, &a) || a.width < 8 || a.height < 8) return 1;
    XImage *im = XGetImage(dpy, p.w, 0, 0, a.width, a.height, AllPlanes, ZPixmap);
    if (!im) {
        printf("paint 0x%lx pid=%d name=\"%s\" GRAB-FAILED %dx%d\n", (unsigned long)p.w, (int)p.pid, p.name,
               a.width, a.height);
        return 1;
    }
    unsigned step_x = a.width > 64 ? a.width / 64 : 1, step_y = a.height > 64 ? a.height / 64 : 1;
    unsigned long n = 0, lit = 0, r = 0, g = 0, b = 0, distinct = 0, seen[64] = {0};
    for (unsigned y = 0; y < (unsigned)a.height; y += step_y)
        for (unsigned x = 0; x < (unsigned)a.width; x += step_x) {
            unsigned long v = XGetPixel(im, (int)x, (int)y);
            unsigned long cr = (v >> 16) & 0xff, cg = (v >> 8) & 0xff, cb = v & 0xff;
            unsigned long key = ((cr >> 4) << 8) | ((cg >> 4) << 4) | (cb >> 4);
            int found = 0;
            n++;
            r += cr;
            g += cg;
            b += cb;
            if (cr | cg | cb) lit++;
            for (unsigned k = 0; k < distinct && !found; k++) found = seen[k] == key;
            if (!found && distinct < 64) seen[distinct++] = key;
        }
    XDestroyImage(im);
    printf("paint 0x%lx pid=%d name=\"%s\" size=%ux%u nonblack=%.1f%% colours=%lu mean=%02lx%02lx%02lx\n",
           (unsigned long)p.w, (int)p.pid, p.name, a.width, a.height, n ? 100.0 * (double)lit / (double)n : 0.0,
           distinct, n ? r / n : 0, n ? g / n : 0, n ? b / n : 0);
    return 0;
}

int main(int argc, char **argv) {
    int wait_s = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--pid") && i + 1 < argc)
            want_pid = (pid_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--name") && i + 1 < argc)
            want_name = argv[++i];
        else if (!strcmp(argv[i], "--wait") && i + 1 < argc)
            wait_s = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--all"))
            want_all = 1;
        else {
            fprintf(stderr, "usage: %s [--pid N] [--name S] [--wait S] [--all]\n", argv[0]);
            return 2;
        }
    }
    dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "paint: no display\n");
        return 3;
    }
    time_t end = time(NULL) + wait_s;
    do {
        chosen = (struct pick){0};
        scan(DefaultRootWindow(dpy), 0);
        if (want_all || chosen.w) break;
        sleep(1);
    } while (time(NULL) < end);
    if (want_all) {
        XCloseDisplay(dpy);
        return 0;
    }
    if (!chosen.w) {
        printf("paint none (no such window)\n");
        XCloseDisplay(dpy);
        return 1;
    }
    int rc = sample(chosen);
    XCloseDisplay(dpy);
    return rc;
}
