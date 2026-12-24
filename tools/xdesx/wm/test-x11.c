/* A real X client and a second competing WM on test-wm.sh's private Xvfb. */
#define _POSIX_C_SOURCE 200809L
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xfixes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static Display *d;
static Window root;
static pid_t manager, rival;

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

/* The X server and the manager run independently. Wait for the observable
 * effect of each request, rather than assuming a round trip includes the WM. */
#define AWAIT(expr) do { \
    int tries = 300; \
    while (!(expr)) { \
        if (!--tries) { fprintf(stderr, "TIMEOUT %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } \
        nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL); \
    } \
} while (0)

static pid_t start(const char *path, int marker) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        close(ConnectionNumber(d));
        if (marker >= 0) {
            if (dup2(marker, 3) < 0) _exit(127);
            if (marker != 3) close(marker);
            execl(path, path, "--ready-fd", "3", (char *)NULL);
        } else {
            execl(path, path, (char *)NULL);
        }
        perror("exec xdesx-wm");
        _exit(127);
    }
    return pid;
}

static void stop(pid_t pid) {
    if (pid > 0) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
}

static void cleanup(void) {
    stop(rival);
    stop(manager);
}

static Atom atom(const char *name) { return XInternAtom(d, name, False); }

/* All properties used by the test are 32-bit XIDs, atoms or WM_STATE. */
static unsigned long value(Window w, const char *name, Atom type, int index) {
    Atom actual;
    int format;
    unsigned long n, after;
    unsigned char *data = NULL;
    CHECK(XGetWindowProperty(d, w, atom(name), 0, 64, False, type,
                             &actual, &format, &n, &after, &data) == Success);
    CHECK(actual == None || (actual == type && format == 32 && !after));
    unsigned long result = index < 0 ? n : (unsigned long)index < n ? ((unsigned long *)data)[index] : 0;
    XFree(data);
    return result;
}

static Window active(void) { return value(root, "_NET_ACTIVE_WINDOW", XA_WINDOW, 0); }
static Window owner(Window w) { return value(w, "_NET_SUPPORTING_WM_CHECK", XA_WINDOW, 0); }
static Window client(int i) { return value(root, "_NET_CLIENT_LIST", XA_WINDOW, i); }
static int state(Window w) { return (int)value(w, "WM_STATE", atom("WM_STATE"), 0); }

static int includes(Window w, const char *property, Atom a) {
    unsigned long count = value(w, property, XA_ATOM, -1);
    for (unsigned long i = 0; i < count; ++i)
        if (value(w, property, XA_ATOM, (int)i) == a) return 1;
    return 0;
}

static int has(Window w, Atom a) { return includes(w, "_NET_WM_STATE", a); }

static Window input_focus(void) {
    Window current;
    int revert;
    XGetInputFocus(d, &current, &revert);
    return current;
}

static int focused(Window w) { return active() == w && input_focus() == w; }

static int mapped(Window w) {
    XWindowAttributes attr;
    CHECK(XGetWindowAttributes(d, w, &attr));
    return attr.map_state == IsViewable;
}

static int geometry(Window w, int x, int y, int width, int height) {
    XWindowAttributes a;
    CHECK(XGetWindowAttributes(d, w, &a));
    return a.x == x && a.y == y && a.width == width && a.height == height;
}

static Window create(const char *name) {
    Window w = XCreateSimpleWindow(d, root, 40, 50, 320, 180, 0, 0, 0);
    XStoreName(d, w, name);
    Atom protocol = atom("WM_DELETE_WINDOW");
    XSetWMProtocols(d, w, &protocol, 1);
    return w;
}

static void message(Window w, const char *name, long a, long b, long c, long button, long source) {
    XEvent event = {.xclient = {.type = ClientMessage, .window = w, .message_type = atom(name),
                                .format = 32, .data.l = {a, b, c, button, source}}};
    CHECK(XSendEvent(d, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &event));
    XFlush(d);
}

static void request(Window w, const char *name, long a, long b, long c) {
    message(w, name, a, b, c, 0, 0);
}

/* Ask the WM for a reply on the same connection. This puts a barrier after
 * grabbing or releasing the keyboard/pointer, before injecting more events. */
static void settle(Window w) {
    XDeleteProperty(d, w, atom("_NET_FRAME_EXTENTS"));
    request(w, "_NET_REQUEST_FRAME_EXTENTS", 0, 0, 0);
    AWAIT(value(w, "_NET_FRAME_EXTENTS", XA_CARDINAL, -1) == 4);
}

static void key(KeySym sym) {
    KeyCode code = XKeysymToKeycode(d, sym);
    CHECK(code && XTestFakeKeyEvent(d, code, True, 0) && XTestFakeKeyEvent(d, code, False, 0));
    XFlush(d);
}

static int stacked_above(Window upper,Window lower) {
    Window parent,r,*kids=NULL;
    unsigned n;
    CHECK(XQueryTree(d,root,&r,&parent,&kids,&n));
    int up=-1,down=-1;
    for (unsigned i=0;i<n;i++) {
        if (kids[i]==upper) up=(int)i;
        if (kids[i]==lower) down=(int)i;
    }
    if (kids) XFree(kids);
    return down>=0 && up>down;
}

static Window decoration_for(Window child, const char *property) {
    Window parent, r, *kids = NULL, found = None;
    unsigned int n = 0;
    CHECK(XQueryTree(d, root, &r, &parent, &kids, &n));
    for (unsigned int i = 0; i < n; ++i)
        if (value(kids[i], property, XA_WINDOW, 0) == child) found = kids[i];
    if (kids) XFree(kids);
    return found;
}

static Window title_for(Window w) { return decoration_for(w, "_XDESX_FRAME_FOR"); }

static int preview(Window w) {
    Window p = decoration_for(w, "_XDESX_RESIZE_PREVIEW");
    if (!p) return 0;
    XWindowAttributes a;
    CHECK(XGetWindowAttributes(d, p, &a) && a.override_redirect && a.map_state == IsViewable);
    return 1;
}

static Window list;
/* The window marked in the Alt+Tab list, if the list is shown. */
static Window marked(void) {
    Window parent,r,*kids=NULL,found=None;
    unsigned n=0;
    XGrabServer(d); /* the list can go between two replies */
    CHECK(XQueryTree(d,root,&r,&parent,&kids,&n));
    list=None;
    for (unsigned i=0;i<n;i++) {
        Window w=value(kids[i],"_XDESX_SWITCHER",XA_WINDOW,0);
        if (w && mapped(kids[i])) { found=w; list=kids[i]; }
    }
    if (kids) XFree(kids);
    XUngrabServer(d);
    XFlush(d);
    return found;
}

/* Call after settle() so even a resize followed by an immediate restore
 * counts as two notifications in the application, not zero. */
static int configures(Window w) {
    int count = 0;
    XEvent event;
    while (XCheckTypedWindowEvent(d, w, ConfigureNotify, &event)) ++count;
    return count;
}

static void begin_drag(Window w, int direction, int x, int y) {
    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), x, y, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, True, 0));
    XEvent e;
    AWAIT(XCheckTypedWindowEvent(d, w, ButtonPress, &e));
    /* Release the client's implicit button grab before requesting a WM drag. */
    XUngrabPointer(d, CurrentTime);
    message(w, "_NET_WM_MOVERESIZE", x, y, direction, Button1, 1);
    settle(w);
}

static void release_at(Window w, int x, int y) {
    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), x, y, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, False, 0));
    settle(w);
}

static void click_at(Window barrier, int x, int y, unsigned button) {
    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), x, y, 0));
    CHECK(XTestFakeButtonEvent(d, button, True, 0));
    CHECK(XTestFakeButtonEvent(d, button, False, 0));
    settle(barrier);
}

static void input(Window first, Window second) {
    int event, error, major, minor;
    CHECK(XTestQueryExtension(d, &event, &error, &major, &minor));
    XSelectInput(d, first, ButtonPressMask | ButtonReleaseMask);
    XSelectInput(d, second, ButtonPressMask | ButtonReleaseMask);
    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), 60, 70, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, True, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, False, 0));
    AWAIT(focused(first));
    XEvent e;
    AWAIT(XCheckTypedWindowEvent(d, first, ButtonPress, &e));
    CHECK(e.xbutton.button == Button1 && e.xbutton.x_root == 60 && e.xbutton.y_root == 70);
    AWAIT(XCheckTypedWindowEvent(d, first, ButtonRelease, &e));
    CHECK(!XCheckTypedWindowEvent(d, first, ButtonPress, &e));

    request(second, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    AWAIT(focused(second));
    message(second, "_NET_WM_MOVERESIZE", 0, 0, 10, 0, 2);
    settle(second);
    key(XK_Right);
    AWAIT(geometry(second, 80, 90, 480, 300));
    key(XK_Escape);
    AWAIT(geometry(second, 70, 90, 480, 300));
    XSelectInput(d, second, ButtonPressMask | ButtonReleaseMask | StructureNotifyMask);
    message(second, "_NET_WM_MOVERESIZE", 0, 0, 9, 0, 2);
    settle(second);
    key(XK_Down);
    key(XK_Down);
    key(XK_Up);
    settle(second);
    CHECK(preview(second) && geometry(second, 70, 90, 480, 300) && configures(second) == 0);
    key(XK_Return);
    settle(second);
    CHECK(!preview(second) && geometry(second, 70, 90, 480, 310) && configures(second) == 1);

    message(second, "_NET_WM_MOVERESIZE", 0, 0, 9, 0, 2);
    settle(second);
    key(XK_Right);
    settle(second);
    CHECK(preview(second));
    key(XK_Escape);
    settle(second);
    CHECK(!preview(second) && geometry(second, 70, 90, 480, 310) && configures(second) == 0);

    /* A client may change its own layout mid-drag. A late release must not
     * replace that new geometry with a stale preview. */
    begin_drag(second, 4, 110, 120);
    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), 150, 150, 0));
    settle(second);
    CHECK(preview(second));
    XResizeWindow(d, second, 490, 310);
    settle(second);
    CHECK(!preview(second) && geometry(second, 70, 90, 490, 310) && configures(second) == 1);
    release_at(second, 166, 152);
    CHECK(geometry(second, 70, 90, 490, 310) && configures(second) == 0);
    XResizeWindow(d, second, 480, 310);
    settle(second);
    CHECK(configures(second) == 1);

    begin_drag(second, 4, 110, 120);
    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), 130, 130, 0));
    settle(second);
    CHECK(preview(second));
    release_at(second, 110, 120);
    CHECK(!preview(second) && geometry(second, 70, 90, 480, 310) && configures(second) == 0);

    begin_drag(second, 8, 110, 120);
    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), 125, 135, 0));
    settle(second);
    CHECK(!preview(second) && geometry(second, 85, 105, 480, 310));
    release_at(second, 138, 139);
    AWAIT(geometry(second, 98, 109, 480, 310));
    message(second, "_NET_WM_MOVERESIZE", 0, 0, 10, 0, 2);
    settle(second);
    key(XK_Left);
    AWAIT(geometry(second, 88, 109, 480, 310));
    message(second, "_NET_WM_MOVERESIZE", 0, 0, 11, 0, 2);
    AWAIT(geometry(second, 98, 109, 480, 310));
    /* A button already released before the request cannot leave either device grabbed. */
    message(second, "_NET_WM_MOVERESIZE", 110, 120, 8, Button1, 1);
    settle(second);
    CHECK(XGrabKeyboard(d, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess);
    CHECK(XGrabPointer(d, root, False, ButtonPressMask, GrabModeAsync, GrabModeAsync,
                       None, None, CurrentTime) == GrabSuccess);
    XUngrabKeyboard(d, CurrentTime);
    XUngrabPointer(d, CurrentTime);

    XSizeHints hints = {.flags = PMinSize | PBaseSize | PResizeInc, .min_width = 450, .min_height = 300,
                        .width_inc = 10, .height_inc = 5};
    XSetWMNormalHints(d, second, &hints);
    begin_drag(second, 0, 100, 111);
    (void)configures(second); /* Discard the live moves above. */
    for (int step = 1; step <= 4; ++step) {
        CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), 100 + 3*step, 111 + 2*step, 0));
        settle(second);
        CHECK(preview(second) && focused(second) && client(-1) == 2);
        CHECK(geometry(second, 98, 109, 480, 310) && configures(second) == 0);
    }
    release_at(second, 114, 146);
    CHECK(!preview(second) && geometry(second, 118, 119, 460, 300) && configures(second) == 1);
    puts("PASS focus-click replay, live moves, pointer and keyboard resize on commit, size hints and cancellation");
}

static int received(Window w, Atom protocol, Time *time) {
    XEvent e;
    while (XCheckTypedWindowEvent(d, w, ClientMessage, &e))
        if (e.xclient.message_type == atom("WM_PROTOCOLS") && e.xclient.format == 32 &&
            (Atom)e.xclient.data.l[0] == protocol) {
            if (time) *time = (Time)e.xclient.data.l[1];
            return 1;
        }
    return 0;
}

static void modifier(KeySym sym, Bool down) {
    KeyCode code=XKeysymToKeycode(d,sym);
    CHECK(code && XTestFakeKeyEvent(d,code,down,0));
    XFlush(d);
}

static void chord(KeySym mod, KeySym sym) {
    modifier(mod,True);
    key(sym);
    modifier(mod,False);
}

static void frame_press(Window w, int x, int y) {
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),x,y,0));
    CHECK(XTestFakeButtonEvent(d,Button1,True,0));
    settle(w);
}

static int diagonal_cursor(int size,int slope) {
    XFixesCursorImage *image=XFixesGetCursorImage(d);
    if (!image) return 0;
    int centered=image->width==size && image->height==size &&
                 image->xhot==size/2 && image->yhot==size/2;
    long long moment=0;
    for (int y=0;y<image->height;y++) for (int x=0;x<image->width;x++)
        moment+=(long long)((image->pixels[y*image->width+x]>>24)&255)*
                 (x-image->xhot)*(y-image->yhot);
    XFree(image);
    return centered && moment*slope>0;
}

static void decorations(Window previous, int width, int height) {
    unsigned long scale=125;
    XChangeProperty(d,root,atom("_XDESX_PANEL_SCALE"),XA_CARDINAL,32,PropModeReplace,
                    (unsigned char *)&scale,1);
    Window w=create("framed terminal");
    XSetClassHint(d,w,&(XClassHint){.res_name="terminal",.res_class="Xfce4-terminal"});
    XResizeWindow(d,w,817,752);
    XSizeHints hints={.flags=PResizeInc|PBaseSize,.base_width=17,.base_height=12,
                      .width_inc=10,.height_inc=20};
    XSetWMNormalHints(d,w,&hints);
    XMapWindow(d,w);
    AWAIT(focused(w));
    Window title=title_for(w);
    CHECK(title && mapped(title) && client(-1)==4);
    int h=12+((height-32-40-12)/20)*20;
    CHECK(geometry(w,40,72,817,h));
    CHECK(geometry(title,40,32,817,40));
    CHECK(value(w,"_NET_FRAME_EXTENTS",XA_CARDINAL,2)==40);
    XMoveResizeWindow(d,w,120,160,417,232);
    AWAIT(geometry(w,120,160,417,232) && geometry(title,120,120,417,40));
    CHECK(value(w,"_XDESX_FRAME_STYLE",XA_CARDINAL,0)==11);
    for (int corner=0;corner<4;corner++) {
        int left=corner==0 || corner==3, top=corner<2;
        int x=left?119:538, y=top?119:393;
        int slope=left==top ? 1 : -1;
        CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),x,y,0));
        AWAIT(diagonal_cursor(30,slope));
        if (!corner) {
            /* The panel replaces named theme cursors on a different connection. */
            Cursor arrow=XCreateFontCursor(d,XC_left_ptr);
            XFixesChangeCursorByName(d,arrow,"top_left_corner");
            XFixesChangeCursorByName(d,arrow,"nwse-resize");
            XFreeCursor(d,arrow);
            XSync(d,False);
            CHECK(diagonal_cursor(30,slope));
        }
        frame_press(w,x,y);
        CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),300,200,0));
        AWAIT(preview(w) && diagonal_cursor(30,slope));
        release_at(w,x+(left?-20:20),y+(top?-20:20));
        AWAIT(geometry(w,left?100:120,top?140:160,437,252));
        XMoveResizeWindow(d,w,120,160,417,232);
        AWAIT(geometry(w,120,160,417,232));
    }
    unsigned long theme=1;
    unsigned long light=value(w,"_XDESX_FRAME_STYLE",XA_CARDINAL,2);
    XChangeProperty(d,root,atom("_XDESX_PREFER_DARK"),XA_CARDINAL,32,PropModeReplace,
                    (unsigned char *)&theme,1);
    AWAIT(value(w,"_XDESX_FRAME_STYLE",XA_CARDINAL,2)!=light);
    XDeleteProperty(d,root,atom("_XDESX_PREFER_DARK"));
    AWAIT(value(w,"_XDESX_FRAME_STYLE",XA_CARDINAL,2)==light);
    for (unsigned long ui=100;ui<=300;ui+=50) {
        XChangeProperty(d,root,atom("_XDESX_PANEL_SCALE"),XA_CARDINAL,32,PropModeReplace,
                        (unsigned char *)&ui,1);
        AWAIT(value(w,"_XDESX_FRAME_STYLE",XA_CARDINAL,0)==(9*ui+50)/100);
        CHECK(value(w,"_XDESX_FRAME_STYLE",XA_CARDINAL,1)==(ui+50)/100);
        XWindowAttributes attr;
        CHECK(XGetWindowAttributes(d,title,&attr));
        CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),attr.x-1,attr.y-1,0));
        AWAIT(diagonal_cursor(24*ui/100,1));
    }
    XChangeProperty(d,root,atom("_XDESX_PANEL_SCALE"),XA_CARDINAL,32,PropModeReplace,
                    (unsigned char *)&scale,1);
    AWAIT(geometry(title,120,120,417,40));
    puts("PASS XFixes cursor images: centered hotspot and diagonal orientation in all four hover and drag grabs, 24-72px at 100-300 percent");
    puts("PASS all four external diagonal resize corners, dark/light stroke and 100-300 percent UI scales");
    frame_press(w,170,140);
    release_at(w,195,170);
    AWAIT(geometry(w,145,190,417,232) && geometry(title,145,150,417,40));
    frame_press(w,564,280);
    XSelectInput(d,w,StructureNotifyMask);
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),574,280,0));
    settle(w);
    CHECK(preview(w) && geometry(w,145,190,417,232) && geometry(title,145,150,417,40));
    CHECK(configures(w)==0);
    release_at(w,584,280);
    CHECK(!preview(w) && geometry(w,145,190,437,232) && geometry(title,145,150,437,40));
    CHECK(configures(w)==1);
    chord(XK_Super_L,XK_Left);
    AWAIT(geometry(w,0,72,width/2,height-72));
    chord(XK_Super_L,XK_Right);
    AWAIT(geometry(w,width/2,72,width-width/2,height-72));
    request(w,"_XDESX_TILE_WINDOW",1,0,0);
    AWAIT(geometry(w,0,72,width/2,height-72));
    request(w,"_XDESX_TILE_WINDOW",0,0,0);
    AWAIT(geometry(w,145,190,437,232));
    /* Title bars take 40 out of each quarter. */
    int half=(height-32)/2, lower=32+half+40, rest=height-lower;
    chord(XK_Super_L,XK_Left);
    chord(XK_Super_L,XK_Down);
    AWAIT(geometry(w,0,lower,width/2,rest));
    chord(XK_Super_L,XK_Up);
    AWAIT(geometry(w,0,72,width/2,height-72));
    chord(XK_Super_L,XK_Up);
    AWAIT(geometry(w,0,72,width/2,half-40) && geometry(title,0,32,width/2,40));
    chord(XK_Super_L,XK_Right);
    AWAIT(geometry(w,width/2,72,width-width/2,half-40));
    request(w,"_XDESX_TILE_WINDOW",6,0,0);
    AWAIT(geometry(w,width/2,lower,width-width/2,rest));
    request(w,"_XDESX_TILE_WINDOW",7,0,0);
    settle(w);
    CHECK(geometry(w,width/2,lower,width-width/2,rest));
    request(w,"_XDESX_TILE_WINDOW",0,0,0);
    AWAIT(geometry(w,145,190,437,232));
    /* Dragging to an edge shows where a release would put the window. */
    frame_press(w,200,170);
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),2,400,0));
    settle(w);
    CHECK(preview(w));
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),300,400,0));
    settle(w);
    CHECK(!preview(w));
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),2,60,0));
    settle(w);
    CHECK(preview(w));
    release_at(w,2,60);
    CHECK(!preview(w));
    AWAIT(geometry(w,0,72,width/2,half-40));
    request(w,"_XDESX_TILE_WINDOW",0,0,0);
    XMoveResizeWindow(d,w,145,190,437,232);
    AWAIT(geometry(w,145,190,437,232));
    puts("PASS quarters by shortcut, request and drag, with a preview of the drop");
    chord(XK_Super_L,XK_Up);
    AWAIT(geometry(w,0,72,width,height-72));
    chord(XK_Super_L,XK_Down);
    AWAIT(geometry(w,145,190,437,232));
    for (int round=0;round<20;++round) {
        request(w,"_NET_WM_STATE",1,atom("_NET_WM_STATE_FULLSCREEN"),0);
        AWAIT(geometry(w,0,0,width,height) && !mapped(title) && value(w,"_XDESX_FRAME_STYLE",XA_CARDINAL,-1)==0 &&
              value(w,"_NET_FRAME_EXTENTS",XA_CARDINAL,2)==0);
        request(w,"_NET_WM_STATE",0,atom("_NET_WM_STATE_FULLSCREEN"),0);
        AWAIT(geometry(w,145,190,437,232) && mapped(title));
    }
    Atom native=atom("_XDESX_NATIVE_FULLSCREEN");
    Atom protocols[]={atom("WM_DELETE_WINDOW"),native};
    XSetWMProtocols(d,w,protocols,2);
    settle(w);
    frame_press(w,442,168);
    release_at(w,442,168);
    AWAIT(received(w,native,NULL));
    frame_press(w,482,168);
    release_at(w,482,168);
    AWAIT(!mapped(w) && !mapped(title) && focused(previous));
    request(w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(mapped(w) && mapped(title) && focused(w));
    /* Holding Alt only marks a window. Escape leaves everything as it was. */
    modifier(XK_Alt_L,True);
    key(XK_Tab);
    AWAIT(marked()==previous);
    CHECK(focused(w));
    key(XK_Escape);
    AWAIT(!marked());
    CHECK(focused(w));
    modifier(XK_Alt_L,False);
    settle(w);
    /* The last two windows alternate. */
    chord(XK_Alt_L,XK_Tab);
    AWAIT(focused(previous) && !marked());
    chord(XK_Alt_L,XK_Tab);
    AWAIT(focused(w));
    /* Passing over a minimized window does not restore it. A click picks one. */
    Window second=client(1);
    CHECK(XIconifyWindow(d,second,DefaultScreen(d)));
    AWAIT(!mapped(second));
    modifier(XK_Alt_L,True);
    key(XK_Tab);
    AWAIT(marked()==previous);
    key(XK_Tab);
    AWAIT(marked()==second);
    key(XK_Tab);
    AWAIT(marked()==w);
    CHECK(!mapped(second) && focused(w) && stacked_above(list,w));
    XWindowAttributes box;
    CHECK(XGetWindowAttributes(d,list,&box));
    /* The border below the last card belongs to no window. */
    click_at(w,box.x+60,box.y+box.height-3,Button1);
    AWAIT(!marked());
    CHECK(focused(w) && !mapped(second));
    key(XK_Tab);
    AWAIT(marked()==previous);
    click_at(w,box.x+15+2*290+45,box.y+60,Button1); /* the third card at 125% */
    AWAIT(focused(second) && mapped(second) && !marked());
    modifier(XK_Alt_L,False);
    request(previous,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(previous));
    request(w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(w));
    puts("PASS window list: recent order, cancel, minimized windows and mouse");
    modifier(XK_Shift_L,True);
    chord(XK_Alt_L,XK_Tab);
    modifier(XK_Shift_L,False);
    AWAIT(active()==client(1));
    request(w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(w));
    chord(XK_Alt_L,XK_F4);
    AWAIT(received(w,atom("WM_DELETE_WINDOW"),NULL));
    unsigned long motif[]={2,0,0,0,0};
    XChangeProperty(d,w,atom("_MOTIF_WM_HINTS"),atom("_MOTIF_WM_HINTS"),32,PropModeReplace,
                    (unsigned char *)motif,5);
    settle(w);
    CHECK(!title_for(w) && value(w,"_NET_FRAME_EXTENTS",XA_CARDINAL,2)==0);
    unsigned long enabled=1;
    XChangeProperty(d,w,atom("_XDESX_TITLEBAR_RULE"),XA_CARDINAL,32,PropModeReplace,
                    (unsigned char *)&enabled,1);
    settle(w);
    CHECK(title_for(w) && value(w,"_NET_FRAME_EXTENTS",XA_CARDINAL,2)==40);
    XDestroyWindow(d,w);
    XDeleteProperty(d,root,atom("_XDESX_PANEL_SCALE"));
    request(previous,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(previous) && client(-1)==3);
    puts("PASS decorations, work-area fit, frame drag/resize, 20 fullscreen round trips, native fullscreen, shortcuts and title rule");
}

/* A window may ask not to be focused, or not answer at all. */
static void quiet_and_silent(Window user) {
    Atom attention=atom("_NET_WM_STATE_DEMANDS_ATTENTION"), ping=atom("_NET_WM_PING");
    Window w=create("opened in the background");
    Atom protocols[]={atom("WM_DELETE_WINDOW"),ping};
    XSetWMProtocols(d,w,protocols,2);
    unsigned long never=0;
    XChangeProperty(d,w,atom("_NET_WM_USER_TIME"),XA_CARDINAL,32,PropModeReplace,(unsigned char *)&never,1);
    unsigned long before=value(root,"_NET_CLIENT_LIST",XA_WINDOW,-1);
    XMapWindow(d,w);
    AWAIT(mapped(w) && has(w,attention));
    settle(w);
    CHECK(focused(user) && stacked_above(user,w));
    /* So does its dialog. One of the window in use stays in front. */
    for (int own=0;own<2;own++) {
        Window dialog=create("background dialog");
        XSetTransientForHint(d,dialog,own ? user : w);
        XChangeProperty(d,dialog,atom("_NET_WM_USER_TIME"),XA_CARDINAL,32,PropModeReplace,(unsigned char *)&never,1);
        XMapWindow(d,dialog);
        AWAIT(mapped(dialog) && state(dialog)==NormalState);
        settle(dialog);
        CHECK(focused(user) && has(dialog,attention)==!own);
        CHECK(own ? stacked_above(dialog,user) : stacked_above(user,dialog) && stacked_above(dialog,w));
        XDestroyWindow(d,dialog);
        AWAIT(value(root,"_NET_CLIENT_LIST",XA_WINDOW,-1)==before+1);
    }
    request(w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(w) && !has(w,attention));
    request(w,"_NET_WM_STATE",1,attention,0);
    request(user,"_NET_WM_STATE",1,attention,0);
    AWAIT(has(user,attention));
    CHECK(!has(w,attention));
    request(user,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(user) && !has(user,attention));
    puts("PASS windows opened in the background and requests for attention");

    Time asked=0;
    request(w,"_NET_CLOSE_WINDOW",CurrentTime,0,0);
    AWAIT(received(w,protocols[0],NULL));
    AWAIT(received(w,ping,&asked));
    CHECK(asked && value(w,"_XDESX_CLOSE_PENDING",XA_CARDINAL,0)==asked);
    request(w,"_NET_CLOSE_WINDOW",CurrentTime,0,0);
    AWAIT(received(w,protocols[0],NULL));
    settle(w);
    CHECK(!received(w,ping,NULL));
    message(root,"WM_PROTOCOLS",(long)ping,(long)asked+1,(long)w,0,0);
    settle(w);
    CHECK(value(w,"_XDESX_CLOSE_PENDING",XA_CARDINAL,0)==asked);
    message(root,"WM_PROTOCOLS",(long)ping,(long)asked,(long)w,0,0);
    AWAIT(value(w,"_XDESX_CLOSE_PENDING",XA_CARDINAL,-1)==0);
    /* Without WM_DELETE_WINDOW there is nobody to ask: only the mark, for the panel's question. */
    XDeleteProperty(d,w,atom("WM_PROTOCOLS"));
    settle(w);
    request(w,"_NET_CLOSE_WINDOW",CurrentTime,0,0);
    AWAIT(value(w,"_XDESX_CLOSE_PENDING",XA_CARDINAL,-1)==1);
    CHECK(!received(w,protocols[0],NULL) && !received(w,ping,NULL));
    XDestroyWindow(d,w);
    AWAIT(value(root,"_NET_CLIENT_LIST",XA_WINDOW,-1)==before && focused(user));
    puts("PASS close requests wait for the answer to one ping");

    /* XUrgencyHint asks for attention once, and a window of one size is not maximized. */
    w=create("one size");
    XSizeHints one={.flags=PMinSize|PMaxSize,.min_width=320,.max_width=320,.min_height=180,.max_height=180};
    XSetWMNormalHints(d,w,&one);
    XMapWindow(d,w);
    AWAIT(focused(w));
    Atom horiz=atom("_NET_WM_STATE_MAXIMIZED_HORZ"), full=atom("_NET_WM_STATE_FULLSCREEN");
    request(w,"_NET_WM_STATE",1,horiz,atom("_NET_WM_STATE_MAXIMIZED_VERT"));
    request(w,"_XDESX_TILE_WINDOW",1,0,0);
    settle(w);
    CHECK(!has(w,horiz) && value(w,"_XDESX_LAYOUT",XA_CARDINAL,-1)==0);
    request(w,"_NET_WM_STATE",1,full,0);
    AWAIT(has(w,full));
    request(w,"_NET_WM_STATE",0,full,0);
    AWAIT(!has(w,full));
    one.max_width=2000; one.max_height=2000;
    XSetWMNormalHints(d,w,&one);
    request(w,"_NET_WM_STATE",1,horiz,0);
    AWAIT(has(w,horiz));
    request(user,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(user));
    XWMHints urgent={.flags=XUrgencyHint};
    XSetWMHints(d,w,&urgent);
    AWAIT(has(w,attention));
    request(w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(w) && !has(w,attention));
    request(user,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(user));
    XSetWMHints(d,w,&urgent);
    settle(w);
    CHECK(!has(w,attention));
    XDestroyWindow(d,w);
    AWAIT(value(root,"_NET_CLIENT_LIST",XA_WINDOW,-1)==before && focused(user));
    puts("PASS one-size windows and the urgency hint");
}

static unsigned long asked(int index) { return value(root,"_XDESX_PANEL_REQUEST",XA_CARDINAL,index); }

static void press_at(Window barrier, int x, int y, unsigned button) {
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),x,y,0));
    CHECK(XTestFakeButtonEvent(d,button,True,0));
    settle(barrier);
}

static void user_time(Window w, unsigned long time) {
    XChangeProperty(d,w,atom("_NET_WM_USER_TIME"),XA_CARDINAL,32,PropModeReplace,(unsigned char *)&time,1);
}

/* A launch is as old as its startup ID says. Input since then keeps the focus. */
static void slow_start(Window user) {
    const struct { unsigned long used, opened; const char *klass; int waits; } cases[]={
        {100000,97000,"Other",1}, {100000,97000,"Same",0}, {100000,99900,"Other",0},
        {97000,100000,"Other",0}, {200000,97000,"Other",0}, {2000,0xfffffc00ul,"Other",1},
    };
    Atom attention=atom("_NET_WM_STATE_DEMANDS_ATTENTION");
    XClassHint before={0};
    XGetClassHint(d,user,&before);
    XSetClassHint(d,user,&(XClassHint){.res_name="same",.res_class="Same"});
    unsigned long windows=value(root,"_NET_CLIENT_LIST",XA_WINDOW,-1);
    for (unsigned i=0;i<sizeof(cases)/sizeof(*cases);i++) {
        user_time(user,cases[i].used);
        Window w=create("slow start");
        XSetClassHint(d,w,&(XClassHint){.res_name="w",.res_class=(char *)cases[i].klass});
        user_time(w,cases[i].opened);
        XMapWindow(d,w);
        AWAIT(mapped(w) && state(w)==NormalState);
        settle(w);
        CHECK(focused(cases[i].waits ? user : w) && has(w,attention)==cases[i].waits);
        CHECK(!cases[i].waits || stacked_above(user,w));
        XDestroyWindow(d,w);
        AWAIT(value(root,"_NET_CLIENT_LIST",XA_WINDOW,-1)==windows && focused(user));
    }
    XDeleteProperty(d,user,atom("_NET_WM_USER_TIME"));
    if (before.res_class) XSetClassHint(d,user,&before);
    else XDeleteProperty(d,user,XA_WM_CLASS);
    puts("PASS an application that opens late leaves the focus to later input");
}

/* What client.c reads when the keyboard is grabbed: 1 under a held mouse button (a drag), 0 without, -1 no grab. */
static int grab_kind(Window w) {
    XEvent e;
    Window r, child;
    int rx, ry, wx, wy, seen=0;
    unsigned held=0;
    while (XCheckTypedWindowEvent(d,w,FocusOut,&e)) seen|=e.xfocus.mode==NotifyGrab;
    XQueryPointer(d,root,&r,&child,&rx,&ry,&wx,&wy,&held);
    return seen ? (held&(Button1Mask|Button2Mask|Button3Mask))!=0 : -1;
}

/* A window that cannot get as small as the desktop, as on a phone held upright. */
static void beyond_the_desktop(Window user, int width, int height) {
    Window w=create("one size, too wide");
    XSetClassHint(d,w,&(XClassHint){.res_name="mouse",.res_class="Mouse"});
    int wide=width+120, tall=height+100;
    XSizeHints one={.flags=PMinSize|PMaxSize,.min_width=wide,.max_width=wide,.min_height=300,.max_height=300};
    XSetWMNormalHints(d,w,&one);
    XResizeWindow(d,w,wide,300);
    XMapWindow(d,w);
    AWAIT(focused(w) && title_for(w));
    settle(w);
    Window title=title_for(w);
    XWindowAttributes a;
    CHECK(XGetWindowAttributes(d,w,&a));
    int y=a.y;
    CHECK(geometry(w,0,y,wide,300));
    CHECK(geometry(title,0,y-32,width,32)); /* its buttons are in sight */
    modifier(XK_Alt_L,True);
    press_at(w,600,y+100,Button1);
    release_at(w,480,y+100);
    AWAIT(geometry(w,-120,y,wide,300) && geometry(title,-120,y-32,wide,32));
    XResizeWindow(d,w,wide,300); /* the same size again does not move it back */
    settle(w);
    CHECK(geometry(w,-120,y,wide,300));
    one=(XSizeHints){.flags=PMinSize|PMaxSize,.min_width=400,.max_width=400,.min_height=tall,.max_height=tall};
    XSetWMNormalHints(d,w,&one);
    XResizeWindow(d,w,400,tall);
    AWAIT(geometry(w,0,64,400,tall));
    press_at(w,200,600,Button1);
    release_at(w,200,300); /* up to its lower edge and no further */
    modifier(XK_Alt_L,False);
    AWAIT(geometry(w,0,height-tall,400,tall));
    /* Without a minimum size it still has to fit. */
    XDeleteProperty(d,w,XA_WM_NORMAL_HINTS);
    XResizeWindow(d,w,wide,300);
    AWAIT(geometry(w,0,64,width,300));
    XDestroyWindow(d,w);
    AWAIT(focused(user));
    puts("PASS windows with a minimum size beyond the desktop keep it, show their buttons and can be moved");
}

/* Wine supplies a position and gravity but no minimum for the launcher's
 * frameless main window. The content does not shrink with its X window. */
static void launcher_width(Window user, int width) {
    Window w=create("Battle.net");
    XSetClassHint(d,w,&(XClassHint){.res_name="battle.net.exe",.res_class="battle.net.exe"});
    XSizeHints hints={.flags=PPosition|PWinGravity,.win_gravity=StaticGravity};
    XSetWMNormalHints(d,w,&hints);
    unsigned long motif[]={3,0x3e,0,0,0};
    XChangeProperty(d,w,atom("_MOTIF_WM_HINTS"),atom("_MOTIF_WM_HINTS"),32,PropModeReplace,
                    (unsigned char *)motif,5);
    int wide=width+280;
    XMoveResizeWindow(d,w,0,74,wide,300);
    XMapWindow(d,w);
    AWAIT(focused(w));
    settle(w);
    CHECK(geometry(w,0,74,wide,300));
    modifier(XK_Alt_L,True);
    press_at(w,600,200,Button1);
    release_at(w,320,200);
    modifier(XK_Alt_L,False);
    AWAIT(geometry(w,-280,74,wide,300));
    XResizeWindow(d,w,wide,300);
    settle(w);
    CHECK(geometry(w,-280,74,wide,300));
    XResizeWindow(d,w,500,300);
    AWAIT(geometry(w,-280,74,500,300));
    XResizeWindow(d,w,wide,300);
    AWAIT(geometry(w,0,74,wide,300));
    hints.flags|=PMinSize;
    hints.min_width=500;
    hints.min_height=300;
    XSetWMNormalHints(d,w,&hints);
    XResizeWindow(d,w,wide+1,300);
    AWAIT(geometry(w,0,74,width,300));
    XDestroyWindow(d,w);
    AWAIT(focused(user));
    puts("PASS Battle.net keeps its requested width without a minimum and Alt-drag reveals the far edge");
}

static void alt_and_menus(Window user, int width) {
    Window w=create("mouse");
    XSetClassHint(d,w,&(XClassHint){.res_name="mouse",.res_class="Mouse"});
    XSelectInput(d,w,ButtonPressMask|ButtonReleaseMask|FocusChangeMask);
    XMapWindow(d,w);
    AWAIT(focused(w) && title_for(w));
    XMoveResizeWindow(d,w,300,200,400,300); /* title 32 */
    AWAIT(geometry(w,300,200,400,300));
    XEvent e;
    /* Alt and a button work from anywhere in the window, also unfocused. */
    request(user,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(user));
    XRaiseWindow(d,w);
    settle(w);
    modifier(XK_Alt_L,True);
    press_at(w,600,450,Button1);
    CHECK(focused(w));
    release_at(w,630,460);
    AWAIT(geometry(w,330,210,400,300));
    press_at(w,700,480,Button3);
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),710,490,0));
    settle(w);
    CHECK(preview(w) && geometry(w,330,210,400,300));
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),720,500,0));
    CHECK(XTestFakeButtonEvent(d,Button3,False,0));
    AWAIT(geometry(w,330,210,420,320) && !preview(w));
    press_at(w,340,220,Button3);
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),320,210,0));
    CHECK(XTestFakeButtonEvent(d,Button3,False,0));
    AWAIT(geometry(w,310,200,440,330));
    settle(w);
    CHECK(!XCheckTypedWindowEvent(d,w,ButtonPress,&e));
    /* A fullscreen application and a shared Mac get the click instead. */
    request(w,"_NET_WM_STATE",1,atom("_NET_WM_STATE_FULLSCREEN"),0);
    AWAIT(has(w,atom("_NET_WM_STATE_FULLSCREEN")));
    click_at(w,600,450,Button1);
    AWAIT(XCheckTypedWindowEvent(d,w,ButtonPress,&e));
    AWAIT(XCheckTypedWindowEvent(d,w,ButtonRelease,&e));
    request(w,"_NET_WM_STATE",0,atom("_NET_WM_STATE_FULLSCREEN"),0);
    AWAIT(geometry(w,310,200,440,330));
    Atom protocols[]={atom("WM_DELETE_WINDOW"),atom("_XDESX_NATIVE_FULLSCREEN")};
    XSetWMProtocols(d,w,protocols,2);
    settle(w);
    CHECK(focused(w));
    grab_kind(w);
    press_at(w,600,450,Button1); /* an Android window moves, and keeps the keyboard */
    CHECK(grab_kind(w)==1);
    release_at(w,620,450);
    AWAIT(geometry(w,330,200,440,330));
    key(XK_Tab); /* Alt is still down: the list does take it */
    AWAIT(marked());
    CHECK(grab_kind(w)==0);
    key(XK_Escape);
    AWAIT(!marked());
    CHECK(!XCheckTypedWindowEvent(d,w,ButtonPress,&e));
    XMoveWindow(d,w,310,200);
    AWAIT(geometry(w,310,200,440,330));
    XSetClassHint(d,w,&(XClassHint){.res_name="xdesx.mac.1",.res_class="xdesx.mac.1"});
    settle(w);
    click_at(w,600,450,Button3);
    AWAIT(XCheckTypedWindowEvent(d,w,ButtonPress,&e));
    AWAIT(XCheckTypedWindowEvent(d,w,ButtonRelease,&e));
    /* The wallpaper must not be left with a frozen pointer. */
    CHECK(XIconifyWindow(d,user,DefaultScreen(d)));
    AWAIT(!mapped(user));
    click_at(w,width-5,700,Button1);
    modifier(XK_Alt_L,False);
    request(user,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(user));
    request(w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(w));
    click_at(w,600,450,Button1);
    AWAIT(XCheckTypedWindowEvent(d,w,ButtonPress,&e));
    AWAIT(XCheckTypedWindowEvent(d,w,ButtonRelease,&e));
    puts("PASS Alt with a mouse button: move, resize by corner and clicks left to applications");

    /* Near an edge of the work area the window lines up with it. */
    frame_press(w,400,180);
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),96,52,0));
    settle(w);
    CHECK(geometry(w,0,64,440,330) && !preview(w)); /* asked for 6,72 */
    release_at(w,110,180);
    AWAIT(geometry(w,20,200,440,330));
    puts("PASS a moved window lines up with the work area");

    /* Motion that piled up is one move. The last position always counts. */
    XSync(d,False);
    while (XCheckTypedWindowEvent(d,w,ConfigureNotify,&e)) {}
    XSelectInput(d,w,ButtonPressMask|ButtonReleaseMask|StructureNotifyMask);
    frame_press(w,120,180);
    for (int i=1;i<=400;i++) XTestFakeMotionEvent(d,DefaultScreen(d),120+i,180,0);
    XTestFakeButtonEvent(d,Button1,False,0);
    AWAIT(geometry(w,420,200,440,330));
    settle(w);
    int moves=0;
    while (XCheckTypedWindowEvent(d,w,ConfigureNotify,&e)) moves++;
    printf("INFO 400 queued motions moved the window %d times\n",moves);
    frame_press(w,520,180);
    release_at(w,120,180);
    AWAIT(geometry(w,20,200,440,330));
    XSelectInput(d,w,ButtonPressMask|ButtonReleaseMask);

    /* The Xlib test renderer measures "mouse" at 5 x 8. Arrow follows icon and title. */
    XStoreName(d,w,"mouse");
    XDeleteProperty(d,w,atom("_NET_WM_NAME"));
    settle(w);
    click_at(w,20+32+40+16,184,Button1);
    AWAIT(asked(0)==1 && asked(1)==w && asked(2)==108);
    XDeleteProperty(d,root,atom("_XDESX_PANEL_REQUEST"));
    click_at(w,120,180,Button3);
    AWAIT(asked(0)==1 && asked(1)==w && asked(2)==120 && asked(3)==180);
    XDeleteProperty(d,root,atom("_XDESX_PANEL_REQUEST"));
    chord(XK_Alt_L,XK_space);
    AWAIT(asked(0)==1 && asked(1)==w && asked(2)==20 && asked(3)==200);
    chord(XK_Alt_L,XK_F1);
    AWAIT(asked(0)==2);
    /* The panel has to be able to grab both devices for a menu. */
    CHECK(XGrabKeyboard(d,root,False,GrabModeAsync,GrabModeAsync,CurrentTime)==GrabSuccess);
    CHECK(XGrabPointer(d,root,False,ButtonPressMask,GrabModeAsync,GrabModeAsync,None,None,CurrentTime)==GrabSuccess);
    XUngrabKeyboard(d,CurrentTime);
    XUngrabPointer(d,CurrentTime);
    XDestroyWindow(d,w);
    AWAIT(focused(user));
    puts("PASS window menu and launcher requests to the panel");
}

int main(int argc, char **argv) {
    const char *display = getenv("XDESX_WM_TEST_DISPLAY");
    CHECK(argc == 2 && display && getenv("DISPLAY") && !strcmp(display, getenv("DISPLAY")));
    CHECK((d = XOpenDisplay(display)) != NULL);
    root = DefaultRootWindow(d);
    CHECK(!owner(root));
    atexit(cleanup);

    Window first = create("already open");
    unsigned long shadow[] = {7, 9, 5, 6};
    XChangeProperty(d, first, atom("_GTK_FRAME_EXTENTS"), XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)shadow, 4);
    XMapWindow(d, first);
    CHECK(mapped(first));
    FILE *marker = tmpfile();
    CHECK(marker);
    manager = start(argv[1], fileno(marker));
    char ready[6];
    AWAIT(pread(fileno(marker), ready, sizeof(ready), 0) == (ssize_t)sizeof(ready));
    CHECK(!memcmp(ready, "ready\n", sizeof(ready)));
    fclose(marker);
    Window wm = owner(root);
    CHECK(wm && owner(wm) == wm);
    AWAIT(client(-1) == 1 && client(0) == first && state(first) == NormalState);
    rival = start(argv[1], -1);
    int status;
    AWAIT(waitpid(rival, &status, WNOHANG) == rival);
    rival = 0;
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 127);
    CHECK(owner(root) == wm);
    puts("PASS session ready signal, adoption and exclusive ownership");

    Window second = create("new window");
    XMapWindow(d, second);
    AWAIT(mapped(second) && client(-1) == 2 && client(1) == second && focused(second));
    XMoveResizeWindow(d, second, 70, 90, 480, 300);
    AWAIT(geometry(second, 70, 90, 480, 300));
    Window popup = create("override-redirect popup");
    XChangeWindowAttributes(d, popup, CWOverrideRedirect, &(XSetWindowAttributes){.override_redirect = True});
    XMapWindow(d, popup);
    request(first, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    AWAIT(focused(first) && value(root, "_NET_CLIENT_LIST_STACKING", XA_WINDOW, 1) == first);
    CHECK(mapped(popup) && client(-1) == 2 && client(0) == first && client(1) == second);
    XDestroyWindow(d, popup);
    CHECK(XIconifyWindow(d, first, DefaultScreen(d)));
    Atom hidden = atom("_NET_WM_STATE_HIDDEN");
    AWAIT(!mapped(first) && state(first) == IconicState && has(first, hidden) && focused(second));
    CHECK(client(-1) == 2);
    request(first, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    AWAIT(mapped(first) && state(first) == NormalState && !has(first, hidden) && focused(first));
    puts("PASS map, configure, stacking, popup exclusion, minimize and restore");

    int width = DisplayWidth(d, DefaultScreen(d)), height = DisplayHeight(d, DefaultScreen(d));
    Atom fullscreen = atom("_NET_WM_STATE_FULLSCREEN");
    Atom horiz = atom("_NET_WM_STATE_MAXIMIZED_HORZ"), vert = atom("_NET_WM_STATE_MAXIMIZED_VERT");
    Window panel = XCreateSimpleWindow(d, root, 0, 0, (unsigned)width, 32, 0, 0, 0);
    Atom dock = atom("_NET_WM_WINDOW_TYPE_DOCK");
    unsigned long strut[12] = {[2] = 32, [9] = (unsigned long)width - 1};
    XChangeProperty(d, panel, atom("_NET_WM_WINDOW_TYPE"), XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&dock, 1);
    XChangeProperty(d, panel, atom("_NET_WM_STRUT_PARTIAL"), XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)strut, 12);
    XMapWindow(d, panel);
    AWAIT(mapped(panel) && value(root, "_NET_WORKAREA", XA_CARDINAL, 1) == 32);
    CHECK(focused(first));
    Window utility=create("panel utility");
    XSetTransientForHint(d,utility,panel);
    Atom skip=atom("_NET_WM_STATE_SKIP_TASKBAR");
    XChangeProperty(d,utility,atom("_NET_WM_STATE"),XA_ATOM,32,PropModeReplace,
                    (unsigned char *)&skip,1);
    XSelectInput(d,utility,FocusChangeMask);
    XMapWindow(d,utility);
    AWAIT(focused(utility) && stacked_above(utility,panel));
    XRaiseWindow(d,second);
    settle(second);
    CHECK(stacked_above(utility,panel) && stacked_above(panel,second));
    /* A click propagated from a child (including the launcher toggle) is
     * not a desktop click. The popup dismisses itself on FocusOut. */
    click_at(utility,16,16,Button1);
    click_at(utility,width-10,height-10,Button3);
    CHECK(focused(utility));
    click_at(utility,width-10,height-10,Button1);
    XEvent blur;
    AWAIT(XCheckTypedWindowEvent(d,utility,FocusOut,&blur));
    CHECK(focused(first));
    click_at(first,width-10,height-10,Button1);
    CHECK(focused(first));
    /* With no other visible client, a click must still deliver FocusOut,
     * without restoring either minimized application. */
    request(utility,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(utility));
    CHECK(XIconifyWindow(d,first,DefaultScreen(d)));
    CHECK(XIconifyWindow(d,second,DefaultScreen(d)));
    AWAIT(!mapped(first) && !mapped(second) && focused(utility));
    click_at(utility,width-10,height-10,Button1);
    AWAIT(XCheckTypedWindowEvent(d,utility,FocusOut,&blur));
    CHECK(active() == None && input_focus() == PointerRoot && !mapped(first) && !mapped(second));
    XDestroyWindow(d,utility);
    puts("PASS desktop click blurs panel popup with and without visible applications");
    request(second,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(second));
    request(first,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(first) && stacked_above(panel,first));
    decorations(first,width,height);
    Window settings = XCreateSimpleWindow(d,root,0,0,600,370,0,0,0);
    XMapWindow(d,settings);
    /* No position asked for: centered in the work area. The next one steps aside. */
    int midx=(width-600)/2, midy=32+(height-32-370)/2;
    AWAIT(mapped(settings) && geometry(settings,midx,midy,600,370));
    Window twin=XCreateSimpleWindow(d,root,0,0,600,370,0,0,0);
    XMapWindow(d,twin);
    AWAIT(mapped(twin) && geometry(twin,midx+32,midy+32,600,370));
    XDestroyWindow(d,twin);
    Window pinned=XCreateSimpleWindow(d,root,0,0,600,370,0,0,0);
    XSizeHints wanted={.flags=USPosition};
    XSetWMNormalHints(d,pinned,&wanted);
    XMapWindow(d,pinned);
    AWAIT(mapped(pinned) && geometry(pinned,0,32,600,370));
    XDestroyWindow(d,pinned);
    AWAIT(client(-1)==4);
    puts("PASS new windows open centered, step aside and keep a position the user asked for");
    XMoveWindow(d,settings,100,0);
    AWAIT(geometry(settings,100,32,600,370));
    XDestroyWindow(d,settings);
    AWAIT(focused(first));
    request(first, "_NET_WM_STATE", 1, fullscreen, 0);
    AWAIT(has(first, fullscreen) && geometry(first, -7, -5, width + 16, height + 11));
    request(first, "_NET_WM_STATE", 0, fullscreen, 0);
    AWAIT(!has(first, fullscreen) && geometry(first, 40, 50, 320, 180));
    request(second, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    AWAIT(focused(second));
    request(second, "_NET_WM_STATE", 1, fullscreen, 0);
    AWAIT(has(second, fullscreen) && geometry(second, 0, 0, width, height) && stacked_above(second,panel));
    request(second, "_NET_WM_STATE", 0, fullscreen, 0);
    AWAIT(!has(second, fullscreen) && geometry(second, 70, 90, 480, 300));
    request(second, "_NET_WM_STATE", 1, horiz, vert);
    AWAIT(has(second, horiz) && has(second, vert) && geometry(second, 0, 32, width, height - 32));
    CHECK(stacked_above(panel,second));
    puts("PASS dock, utility and fullscreen stacking after focus and explicit restack");
    /* Keep above: over other windows and their dialogs, below the dock and a
     * focused fullscreen window. */
    Atom above=atom("_NET_WM_STATE_ABOVE");
    CHECK(includes(root,"_NET_SUPPORTED",above) &&
          includes(first,"_NET_WM_ALLOWED_ACTIONS",atom("_NET_WM_ACTION_ABOVE")));
    request(first,"_NET_WM_STATE",1,above,0);
    AWAIT(has(first,above) && stacked_above(first,second) && stacked_above(panel,first));
    CHECK(focused(second));
    XRaiseWindow(d,second);
    settle(second);
    AWAIT(stacked_above(first,second));
    request(second,"_NET_WM_STATE",1,fullscreen,0);
    AWAIT(has(second,fullscreen) && stacked_above(second,first));
    request(second,"_NET_WM_STATE",0,fullscreen,0);
    AWAIT(!has(second,fullscreen) && stacked_above(first,second));
    request(first,"_NET_WM_STATE",0,above,0);
    AWAIT(!has(first,above));
    request(second,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(second) && stacked_above(second,first));
    puts("PASS keep above other windows, below the dock and fullscreen, and back");
    /* Show desktop brings back what it minimized, and only that. */
    Window owned=create("modal child"), away=create("minimized before");
    Atom is_modal=atom("_NET_WM_STATE_MODAL");
    XSetTransientForHint(d,owned,first);
    XChangeProperty(d,owned,atom("_NET_WM_STATE"),XA_ATOM,32,PropModeReplace,(unsigned char *)&is_modal,1);
    XMapWindow(d,owned);
    AWAIT(focused(owned));
    XMapWindow(d,away);
    AWAIT(focused(away));
    XIconifyWindow(d,away,DefaultScreen(d));
    request(second,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(!mapped(away) && focused(second));
    for (int round=0;round<2;round++) {
        if (round) chord(XK_Super_L,XK_d);
        else request(root,"_NET_SHOWING_DESKTOP",1,0,0);
        AWAIT(value(root,"_NET_SHOWING_DESKTOP",XA_CARDINAL,0)==1 && active()==None);
        CHECK(!mapped(first) && !mapped(second) && !mapped(owned) && mapped(panel) && has(first,hidden));
        if (round) chord(XK_Super_L,XK_d);
        else request(root,"_NET_SHOWING_DESKTOP",0,0,0);
        AWAIT(value(root,"_NET_SHOWING_DESKTOP",XA_CARDINAL,0)==0 && focused(second));
        CHECK(mapped(first) && mapped(owned) && !mapped(away) && !has(first,hidden));
    }
    chord(XK_Super_L,XK_d);
    AWAIT(active()==None && !mapped(second));
    request(second,"_NET_ACTIVE_WINDOW",2,CurrentTime,0); /* ends it, the rest stays away */
    AWAIT(focused(second) && value(root,"_NET_SHOWING_DESKTOP",XA_CARDINAL,0)==0);
    CHECK(!mapped(first) && !mapped(owned));
    XDestroyWindow(d,owned);
    XDestroyWindow(d,away);
    request(first,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(first) && client(-1)==3);
    request(second,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    AWAIT(focused(second));
    puts("PASS show desktop: modal owner, earlier minimized window, focus, shortcut and early end");
    quiet_and_silent(second);
    slow_start(second);
    beyond_the_desktop(second,width,height);
    launcher_width(second,width);
    alt_and_menus(second,width);
    XDestroyWindow(d, panel);
    AWAIT(value(root, "_NET_WORKAREA", XA_CARDINAL, 3) == (unsigned long)height &&
          geometry(second, 0, 0, width, height));
    request(second, "_NET_WM_STATE", 0, horiz, vert);
    AWAIT(!has(second, horiz) && !has(second, vert) && geometry(second, 70, 90, 480, 300));
    puts("PASS fullscreen with and without client shadows, maximize and restore geometry");

    Window passive = XCreateSimpleWindow(d, root, 720, 20, 200, 80, 0, 0, 0);
    XWMHints no_input = {.flags = InputHint, .input = False};
    XSetWMHints(d, passive, &no_input);
    XMapWindow(d, passive);
    AWAIT(mapped(passive) && client(-1) == 3);
    settle(passive);
    CHECK(focused(second));
    Atom close_action = atom("_NET_WM_ACTION_CLOSE");
    CHECK(includes(second, "_NET_WM_ALLOWED_ACTIONS", close_action));
    CHECK(includes(passive, "_NET_WM_ALLOWED_ACTIONS", close_action));
    request(passive, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    settle(passive);
    CHECK(focused(second));
    XSelectInput(d, second, KeyPressMask);
    XSelectInput(d, passive, KeyPressMask);
    XEvent stroke;
    key(XK_a);
    AWAIT(XCheckTypedWindowEvent(d, second, KeyPress, &stroke));
    CHECK(!XCheckTypedWindowEvent(d, passive, KeyPress, &stroke));
    Atom protocols[] = {atom("WM_TAKE_FOCUS"), atom("WM_DELETE_WINDOW")};
    XSetWMProtocols(d, passive, protocols, 2);
    request(passive, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    Time timestamp = CurrentTime;
    AWAIT(received(passive, protocols[0], &timestamp));
    CHECK(timestamp != CurrentTime);
    AWAIT(active() == passive && input_focus() == None);
    CHECK(includes(passive, "_NET_WM_ALLOWED_ACTIONS", close_action));
    key(XK_b);
    XSync(d, False);
    CHECK(!XCheckTypedEvent(d, KeyPress, &stroke));
    XSetInputFocus(d, passive, RevertToPointerRoot, timestamp);
    AWAIT(focused(passive));
    key(XK_c);
    AWAIT(XCheckTypedWindowEvent(d, passive, KeyPress, &stroke));
    CHECK(!XCheckTypedWindowEvent(d, second, KeyPress, &stroke));
    request(second, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    AWAIT(focused(second));
    XDestroyWindow(d, passive);
    AWAIT(client(-1) == 2 && focused(second));
    puts("PASS no-input focus retention, dynamic WM_TAKE_FOCUS and close protocol");

    input(first, second);

    /* Focus must return to the parent, even when another app held it last. */
    request(first, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0);
    AWAIT(focused(first));
    Window dialog = create("transient");
    XSetTransientForHint(d, dialog, second);
    Atom modal=atom("_NET_WM_STATE_MODAL");
    XChangeProperty(d,dialog,atom("_NET_WM_STATE"),XA_ATOM,32,PropModeReplace,
                    (unsigned char *)&modal,1);
    XMapWindow(d, dialog);
    AWAIT(mapped(dialog) && focused(dialog));
    request(second,"_NET_ACTIVE_WINDOW",2,CurrentTime,0);
    settle(dialog);
    CHECK(focused(dialog));
    request(dialog, "_NET_CLOSE_WINDOW", CurrentTime, 2, 0);
    AWAIT(received(dialog, atom("WM_DELETE_WINDOW"), NULL));
    CHECK(mapped(dialog));
    XDestroyWindow(d, dialog);
    AWAIT(focused(second) && client(-1) == 2);
    XDestroyWindow(d, second);
    AWAIT(client(-1) == 1 && client(0) == first && focused(first));
    /* A client can vanish while its MapRequest is still being processed. */
    for (int i = 0; i < 100; i++) {
        Window flicker = XCreateSimpleWindow(d, root, 40, 50, 100, 100, 0, 0, 0);
        XMapWindow(d, flicker);
        XDestroyWindow(d, flicker);
    }
    Window survivor = create("after churn");
    XMapWindow(d, survivor);
    AWAIT(client(-1) == 2 && client(1) == survivor && focused(survivor));
    message(survivor, "_NET_WM_MOVERESIZE", 0, 0, 9, 0, 2);
    settle(survivor);
    key(XK_Right);
    settle(survivor);
    CHECK(preview(survivor));
    XDestroyWindow(d, survivor);
    AWAIT(client(-1) == 1 && focused(first));
    settle(first);
    CHECK(!preview(survivor));
    XDestroyWindow(d, first);
    AWAIT(client(-1) == 0 && active() == None);
    CHECK(owner(root) == wm);
    puts("PASS WM_DELETE_WINDOW, transient focus return, 100 rapid map/destroy cycles and teardown");
    XCloseDisplay(d);
    return 0;
}
