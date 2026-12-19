/* This process stands for the window manager and for Wine's desktop process, the child for a game that hangs. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static Display *d;
static Window root, lock;

static void list(Window *w, int n) {
    XChangeProperty(d, root, XInternAtom(d, "_NET_CLIENT_LIST", False), XA_WINDOW, 32, PropModeReplace,
                    (unsigned char *) w, n);
    XSync(d, False);
}

static int held(void) {
    if (XGrabPointer(d, root, False, 0, GrabModeAsync, GrabModeAsync, None, None, CurrentTime) != GrabSuccess) return 1;
    XUngrabPointer(d, CurrentTime);
    return 0;
}

/* Two windows and a pointer grab, then nothing more: its connection stays open. */
static pid_t game(int confine, Window *w) {
    int io[2];
    if (pipe(io)) exit(2);
    pid_t pid = fork();
    if (!pid) {
        Display *g = XOpenDisplay(NULL);
        for (int i = 0; i < 2; i++) {
            w[i] = XCreateSimpleWindow(g, root, 0, 0, 200, 200, 0, 0, 0);
            XMapWindow(g, w[i]);
        }
        XSync(g, False);
        if (XGrabPointer(g, confine ? lock : root, False, ButtonPressMask, GrabModeAsync, GrabModeAsync,
                         confine ? lock : None, None, CurrentTime) != GrabSuccess ||
            XGrabKeyboard(g, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess) _exit(3);
        if (write(io[1], w, 2 * sizeof(*w)) < 0) _exit(4);
        for (;;) pause();
    }
    close(io[1]);
    if (read(io[0], w, 2 * sizeof(*w)) != 2 * sizeof(*w)) { fprintf(stderr, "the game did not start\n"); exit(2); }
    close(io[0]);
    return pid;
}

static int failed;
static void check(const char *what, int confine, int left, int back, int expected) {
    Window w[2];
    XWindowAttributes a;
    XMapWindow(d, lock);
    list(NULL, 0);
    pid_t pid = game(confine, w);
    list(w, 2);
    int before = held();
    list(w, left);
    if (back) { usleep(150000); list(w, 1); }
    usleep(800000); /* LOST_GRAB_WAIT of the module is 400 ms */
    int after = held(), keys = XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess;
    if (!keys) XUngrabKeyboard(d, CurrentTime);
    XGetWindowAttributes(d, lock, &a);
    int ok = before && after == expected && keys == expected && (a.map_state == IsViewable) == expected;
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    failed |= !ok;
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    for (int i = 0; i < 100 && held(); i++) usleep(10000);
}

int main(void) {
    if (!(d = XOpenDisplay(NULL))) return 2;
    root = DefaultRootWindow(d);
    XSetWindowAttributes s = {.override_redirect = True};
    lock = XCreateWindow(d, root, 0, 0, 200, 200, 0, 0, InputOnly, CopyFromParent, CWOverrideRedirect, &s);
    check("a hung game without a window lets go of pointer and keyboard", 1, 0, 0, 0);
    check("one of its windows is left: it keeps them", 1, 1, 0, 1);
    check("its window comes back in time: it keeps them", 1, 0, 1, 1);
    check("a tool that picks a place, not confined: it keeps them", 0, 0, 0, 1);
    return failed;
}
