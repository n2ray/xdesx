/* Run on test-wm.sh's private Xvfb, after the plain WM has exited. */
#define _POSIX_C_SOURCE 200809L
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include "probe-pattern.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static Display *d;
static Window root;
static pid_t manager;

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)
#define AWAIT(expr) do { \
    int tries = 300; \
    while (!(expr)) { \
        if (!--tries) { fprintf(stderr, "TIMEOUT %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } \
        nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL); \
    } \
} while (0)

static void stop_wm(void) {
    if (manager > 0) {
        kill(manager, SIGKILL);
        waitpid(manager, NULL, 0);
    }
}

static int visible(Window w, int width, int height) {
    XWindowAttributes a;
    CHECK(XGetWindowAttributes(d, w, &a));
    return a.map_state == IsViewable && a.width == width && a.height == height;
}

static void paint(Drawable w, int x, int width, int height, unsigned long argb) {
    GC gc = XCreateGC(d, w, GCForeground, &(XGCValues){.foreground = argb});
    XFillRectangle(d, w, gc, x, 0, (unsigned)width, (unsigned)height);
    XFreeGC(d, gc);
}

static Pixmap wallpaper(Atom property, unsigned long color) {
    Pixmap p = XCreatePixmap(d, root, 1, 1, DefaultDepth(d, DefaultScreen(d)));
    paint(p, 0, 1, 1, color);
    XChangeProperty(d, root, property, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&p, 1);
    return p;
}

/* Read the root for the final composite, or a separately named window pixmap
 * for its unobscured contents. Never infer either from a WM-private property. */
static unsigned long rgb(Drawable src, int x, int y) {
    XImage *image = XGetImage(d, src, x, y, 1, 1, AllPlanes, ZPixmap);
    CHECK(image);
    unsigned long pixel = XGetPixel(image, 0, 0) & 0xffffff;
    XDestroyImage(image);
    return pixel;
}

static void expect(int x, int y, unsigned long expected, int tolerance, const char *what) {
    unsigned long got = 0;
    for (int i = 0; i < 300; ++i) {
        got = rgb(root, x, y);
        int shift;
        for (shift = 0; shift < 24; shift += 8)
            if (abs((int)((got >> shift) & 255) - (int)((expected >> shift) & 255)) > tolerance) break;
        if (shift == 24) return;
        nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
    }
    fprintf(stderr, "FAIL %s at (%d,%d), expected #%06lx ±%d, got #%06lx\n",
            what, x, y, expected, tolerance, got);
    exit(1);
}

static void popup(Window back) {
    XVisualInfo v;
    CHECK(XMatchVisualInfo(d, DefaultScreen(d), 32, TrueColor, &v));
    XRenderPictFormat *f = XRenderFindVisualFormat(d, v.visual);
    CHECK(f && f->direct.alpha == 24 && f->direct.alphaMask == 255);
    XSetWindowAttributes a = {.override_redirect = True,
        .colormap = XCreateColormap(d, root, v.visual, AllocNone)};
    Window w = XCreateWindow(d, root, 140, 120, 288, 84, 0, 32, InputOutput, v.visual,
                             CWOverrideRedirect | CWBorderPixel | CWBackPixel | CWColormap, &a);
    XMapWindow(d, w);
    paint(w, 0, 96, 84, 0);
    paint(w, 96, 96, 84, 0x80782814);
    paint(w, 192, 96, 84, 0xfff05028);
    expect(380, 150, 0xf05028, 0, "opaque popup");
    expect(188, 150, 0x204080, 0, "transparent popup");
    /* Premultiplied #782814 + (127/255) * #204080. */
    expect(284, 150, 0x884854, 1, "half-transparent popup");
    /* A pure damage update below a stationary popup must be recomposited. */
    paint(back, 0, 580, 360, 0x402040);
    expect(188, 150, 0x402040, 0, "transparent over new content");
    expect(284, 150, 0x983834, 1, "new blend");
    expect(380, 150, 0xf05028, 0, "opaque over new content");
    paint(back, 0, 580, 360, 0x204080);
    expect(284, 150, 0x884854, 1, "restore blend");
    XDestroyWindow(d, w);
    XFreeColormap(d, a.colormap);
    expect(380, 150, 0x204080, 0, "popup closed");
    puts("PASS ARGB popup (0%, 50%, 100%), damage below it and teardown");
}

static void shaped_popup(void) {
    XSetWindowAttributes a = {.override_redirect = True, .background_pixel = 0xefaa12};
    Window w = XCreateWindow(d, root, 140, 120, 240, 80, 0, 24, InputOutput, CopyFromParent,
                             CWOverrideRedirect | CWBackPixel, &a);
    XRectangle half = {0, 0, 120, 80};
    XShapeCombineRectangles(d, w, ShapeBounding, 0, 0, &half, 1, ShapeSet, Unsorted);
    XMapWindow(d, w);
    expect(200, 150, 0xefaa12, 0, "shaped popup left");
    expect(320, 150, 0x204080, 0, "shaped popup right cutout");
    half.x = 120;
    XShapeCombineRectangles(d, w, ShapeBounding, 0, 0, &half, 1, ShapeSet, Unsorted);
    expect(320, 150, 0xefaa12, 0, "swapped shape");
    expect(200, 150, 0x204080, 0, "old shape cleared");
    XShapeCombineMask(d, w, ShapeBounding, 0, 0, None, ShapeSet);
    expect(200, 150, 0xefaa12, 0, "restored rectangle left");
    expect(320, 150, 0xefaa12, 0, "restored rectangle right");
    XDestroyWindow(d, w);
    expect(200, 150, 0x204080, 0, "shaped popup closed");
    puts("PASS 24-bit bounding shape, dynamic change and reset");
}

static Window focus(void) {
    Window w;
    int revert;
    XGetInputFocus(d, &w, &revert);
    return w;
}

static void resize_outline(void) {
    Window w=XCreateSimpleWindow(d,root,100,160,300,180,0,0,0x86bd54);
    XSetClassHint(d,w,&(XClassHint){.res_name="terminal",.res_class="Xfce4-terminal"});
    XMapWindow(d,w);
    AWAIT(focus()==w);
    expect(396,240,0x86bd54,0,"original frame");
    expect(100,160,0xc6c8ce,0,"active left edge meets title");
    expect(399,247,0xc6c8ce,0,"right outline");
    expect(240,339,0xc6c8ce,0,"bottom outline");
    expect(100,339,0x9260bc,0,"bottom left cutout");
    expect(399,339,0x9260bc,0,"bottom right cutout");
    expect(100,128,0x9260bc,0,"top left cutout");
    expect(399,128,0x9260bc,0,"top right cutout");
    expect(180,128,0xc6c8ce,0,"title outline");
    /* Pixel eight is almost half stroke and half wallpaper at radius 12.
     * Both fully opaque and fully transparent binary cuts must fail here. */
    for (int i=0;i<2;++i) {
        int x=i ? 391 : 108;
        expect(x,128,0xab92c5,2,"smooth title edge");
        expect(x,339,0xab92c5,2,"smooth content edge");
    }
    Atom dark=XInternAtom(d,"_XDESX_PREFER_DARK",False);
    unsigned long on=1;
    XChangeProperty(d,root,dark,XA_CARDINAL,32,PropModeReplace,(unsigned char *)&on,1);
    expect(180,128,0x505359,0,"dark title outline");
    expect(240,339,0x505359,0,"dark content outline");
    expect(108,128,0x725a8c,2,"smooth dark title edge");
    expect(391,339,0x725a8c,2,"smooth dark content edge");
    XDeleteProperty(d,root,dark);
    expect(180,128,0xc6c8ce,0,"light outline restored");
    puts("PASS light/dark title and client outlines, four antialiased corners");
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),402,240,0));
    CHECK(XTestFakeButtonEvent(d,Button1,True,0));
    /* Wait for the grab before injecting motion. */
    XSelectInput(d,w,PropertyChangeMask);
    XEvent request={.xclient={.type=ClientMessage,.window=w,.format=32,
        .message_type=XInternAtom(d,"_NET_REQUEST_FRAME_EXTENTS",False)}};
    CHECK(XSendEvent(d,root,False,SubstructureRedirectMask,&request));
    XEvent reply;
    AWAIT(XCheckTypedWindowEvent(d,w,PropertyNotify,&reply) &&
          reply.xproperty.atom==XInternAtom(d,"_NET_FRAME_EXTENTS",False));
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),462,240,0));
    expect(458,240,0x398bf5,0,"moving outline");
    expect(450,129,0x398bf5,0,"outline includes title");
    expect(490,129,0x9260bc,0,"outline clipped");
    expect(450,240,0x9260bc,0,"wallpaper inside extension");
    expect(396,240,0x86bd54,0,"old client kept visible");
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),432,240,0));
    expect(428,240,0x398bf5,0,"contracted outline");
    expect(458,240,0x9260bc,0,"old edge removed");
    expect(450,129,0x9260bc,0,"old title edge removed");
    CHECK(visible(w,300,180));
    CHECK(XTestFakeButtonEvent(d,Button1,False,0));
    AWAIT(visible(w,330,180));
    expect(428,240,0x86bd54,0,"outline replaced by resized client");
    XDestroyWindow(d,w);
    expect(428,240,0x9260bc,0,"outline cleaned up");
    puts("PASS composited resize outline, old content and final bounds");
}

static Window pointer_child(void) {
    Window screen,child;
    int x,y,dx,dy;
    unsigned int mask;
    CHECK(XQueryPointer(d,root,&screen,&child,&x,&y,&dx,&dy,&mask));
    return child;
}

static void handoff(Atom cm) {
    Window existing = XCreateSimpleWindow(d, root, 100, 100, 300, 180, 0, 0, 0x9ca724);
    XSetClassHint(d,existing,&(XClassHint){.res_name="terminal",.res_class="Xfce4-terminal"});
    XSelectInput(d, existing, ButtonPressMask | ButtonReleaseMask);
    XMapWindow(d, existing);
    AWAIT(focus() == existing);
    expect(220, 180, 0x9ca724, 0, "existing client before handoff");

    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),180,82,0));
    Window title=pointer_child();
    CHECK(title && title!=existing);

    Window successor = XCreateSimpleWindow(d, root, 0, 0, 1, 1, 0, 0, 0);
    XSetSelectionOwner(d, cm, successor, CurrentTime);
    CHECK(XGetSelectionOwner(d, cm) == successor);
    /* A mapped client after SelectionClear proves the WM still handles requests.
     * With the overlay gone, painting the real root must now reach the screen. */
    Window next = XCreateSimpleWindow(d, root, 200, 150, 300, 180, 0, 0, 0x518ec1);
    XMapWindow(d, next);
    AWAIT(focus() == next);
    XSetWindowBackground(d, root, 0x263957);
    XClearWindow(d, root);
    expect(89, 89, 0x263957, 0, "uncovered root after handoff");
    expect(220, 180, 0x518ec1, 0, "new client after handoff");

    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), 130, 120, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, True, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, False, 0));
    XEvent event;
    AWAIT(XCheckTypedWindowEvent(d, existing, ButtonPress, &event));
    AWAIT(XCheckTypedWindowEvent(d, existing, ButtonRelease, &event));
    AWAIT(focus() == existing);
    expect(220, 180, 0x9ca724, 0, "raise existing client after handoff");
    XResizeWindow(d,existing,500,180);
    AWAIT(visible(existing,500,180));
    CHECK(XTestFakeMotionEvent(d,DefaultScreen(d),570,82,0));
    AWAIT(pointer_child()==title);
    puts("PASS expanded title hit area after compositor handoff");
    CHECK(XGetSelectionOwner(d, cm) == successor);
    XDestroyWindow(d, existing);
    XDestroyWindow(d, next);
    /* The successor must be able to take exclusive manual redirection. */
    XCompositeRedirectSubwindows(d, root, CompositeRedirectManual);
    XCompositeUnredirectSubwindows(d, root, CompositeRedirectManual);
    XSync(d, False);
    XDestroyWindow(d, successor);
    puts("PASS compositor selection handoff, ordinary desktop, focus and click replay");
}

static void launch(const char *path) {
    manager = fork();
    CHECK(manager >= 0);
    if (!manager) {
        close(ConnectionNumber(d));
        execl(path, path, "--layers", (char *)NULL);
        perror("exec xdesx-wm --layers");
        _exit(127);
    }
}


/* Capture independent X sources, before the device-specific DRI3 import. */
static void probe_patterns(void) {
    Pattern p[XD_LAYERS] = {0};
    for (int i=0; i<XD_LAYERS; ++i) CHECK(open_pattern(d,p+i,i==2 ? 32 : 24,XD_WIDTH,XD_HEIGHT));
    XRenderPictFormat *f = XRenderFindStandardFormat(d,PictStandardARGB32);
    CHECK(f);
    Pixmap target = XCreatePixmap(d,root,XD_WIDTH,XD_HEIGHT,32);
    Picture dest = XRenderCreatePicture(d,target,f,0,NULL);
    unsigned samples = 0;
    for (int frame=0; frame<XD_FRAMES; ++frame) {
        for (int i=0; i<XD_LAYERS; ++i) paint_frame(d,p+i,i,frame);
        for (int i=0; i<XD_LAYERS; ++i) {
            XRenderComposite(d,PictOpSrc,p[i].picture,None,dest,0,0,0,0,0,0,XD_WIDTH,XD_HEIGHT);
            XImage *img = XGetImage(d,target,0,0,XD_WIDTH,XD_HEIGHT,AllPlanes,ZPixmap);
            CHECK(img);
            static const unsigned bg[] = {0xff245bcc,0xff11945b,0xaaa76610};
            static const unsigned stripe[] = {0xff86d7ff,0xff86f7ba,0xe6e6c16a};
            int x0=frame*3%(XD_WIDTH-12), y0=frame*2%(XD_HEIGHT-12);
            for (int y=0; y<XD_HEIGHT; ++y) for (int x=0; x<XD_WIDTH; ++x) {
                int notch=(x>=6 && x<30 && y>=6 && y<10)||(x>=6 && x<10 && y>=6 && y<20);
                int pos=i==0 ? x-x0 : i==1 ? y-y0 : XD_WIDTH-1-x-x0;
                unsigned expected=notch ? 0xffffffff : (pos>=0 && pos<12) ? stripe[i] : bg[i];
                CHECK(XGetPixel(img,x,y) == expected);
                ++samples;
            }
            XDestroyImage(img);
        }
    }
    printf("PASS %u ARGB pixels on %d frames from three off-screen X windows\n",samples,XD_FRAMES);
    XRenderFreePicture(d,dest);
    XFreePixmap(d,target);
    for (int i=0; i<XD_LAYERS; ++i) close_pattern(d,p+i);
}

static void tap(KeySym sym, Bool down) {
    CHECK(XTestFakeKeyEvent(d,XKeysymToKeycode(d,sym),down,0));
    XSync(d,False);
}

/* Windows are 400x250, so they fill a 208x130 preview on a 232x176 card. */
static void previews(void) {
    const unsigned long red=0xd02030, blue=0x2040d0, back=0xf8f8fa, mark=0x2f6bc4;
    Window w[2];
    for (int i=0;i<2;i++) {
        w[i]=XCreateSimpleWindow(d,root,100,100,400,250,0,0,i ? blue : red);
        XSetClassHint(d,w[i],&(XClassHint){.res_name="preview",.res_class="Preview"});
        XMapWindow(d,w[i]);
        AWAIT(visible(w[i],400,250));
    }
    int left=(DisplayWidth(d,DefaultScreen(d))-2*232-24)/2, top=(DisplayHeight(d,DefaultScreen(d))-176-24)/2;
    expect(300,200,blue,0,"newer window");
    for (int minimized=0;minimized<2;minimized++) {
        if (minimized) {
            CHECK(XIconifyWindow(d,w[0],DefaultScreen(d)));
            AWAIT(!visible(w[0],400,250));
        }
        tap(XK_Alt_L,True);
        tap(XK_Tab,True);
        tap(XK_Tab,False);
        expect(left+12+232+116,top+12+77,red,0,minimized ? "preview of a minimized window" : "preview of a covered window");
        expect(left+12+116,top+12+77,blue,0,"preview of the active window");
        expect(left+12+232+4,top+12+77,mark,0,"mark around the chosen preview");
        expect(left+12+4,top+12+77,back,0,"nothing around the other preview");
        tap(XK_Escape,True);
        tap(XK_Escape,False);
        tap(XK_Alt_L,False);
        expect(left+2*232+24-4,top+12,0x9260bc,0,"closed previews");
        if (!minimized) {
            XRaiseWindow(d,w[0]);
            expect(300,200,red,0,"raised window");
            XRaiseWindow(d,w[1]);
            expect(300,200,blue,0,"lowered again");
        }
    }
    XDestroyWindow(d,w[0]);
    XDestroyWindow(d,w[1]);
    puts("PASS window previews, also of covered and minimized windows");
}

int main(int argc, char **argv) {
    const char *display = getenv("XDESX_WM_TEST_DISPLAY");
    CHECK(argc == 2 && display && getenv("DISPLAY") && !strcmp(display, getenv("DISPLAY")));
    CHECK((d = XOpenDisplay(display)) != NULL);
    root = DefaultRootWindow(d);
    Atom cm = XInternAtom(d, "_NET_WM_CM_S0", False);
    CHECK(XGetSelectionOwner(d, cm) == None);
    int major, minor;
    CHECK(XCompositeQueryVersion(d, &major, &minor));
    CHECK(major > 0 || minor >= 3);
    atexit(stop_wm);
    Window incumbent = XCreateSimpleWindow(d, root, 0, 0, 1, 1, 0, 0, 0);
    XSetSelectionOwner(d, cm, incumbent, CurrentTime);
    CHECK(XGetSelectionOwner(d, cm) == incumbent);
    launch(argv[1]);
    int status;
    AWAIT(waitpid(manager, &status, WNOHANG) == manager);
    manager = 0;
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 1);
    CHECK(XGetSelectionOwner(d, cm) == incumbent);
    XDestroyWindow(d, incumbent);
    CHECK(XGetSelectionOwner(d, cm) == None);
    puts("PASS existing compositor keeps its selection");

    Atom background = XInternAtom(d, "_XROOTPMAP_ID", False);
    Pixmap tile = wallpaper(background, 0x162c40);
    launch(argv[1]);
    AWAIT(XGetSelectionOwner(d, cm) != None);
    Window owner = XGetSelectionOwner(d, cm);
    CHECK(owner);
    probe_patterns();
    expect(89, 89, 0x162c40, 0, "initial tiled wallpaper");

    Window back = XCreateSimpleWindow(d, root, 100, 100, 560, 340, 0, 0, 0x912776);
    XSelectInput(d, back, ButtonPressMask | ButtonReleaseMask);
    XMapWindow(d, back);
    expect(220, 190, 0x912776, 0, "lower window");
    Window front = XCreateSimpleWindow(d, root, 80, 80, 620, 400, 0, 0, 0x37b35a);
    XMapWindow(d, front);
    expect(220, 190, 0x37b35a, 0, "fully covering window");

    Pixmap layer = XCompositeNameWindowPixmap(d, back);
    CHECK(rgb(layer, 120, 90) == 0x912776);
    paint(back, 0, 560, 340, 0x315579);
    CHECK(rgb(layer, 120, 90) == 0x315579);
    CHECK(rgb(root, 220, 190) == 0x37b35a);
    XResizeWindow(d, back, 580, 360);
    AWAIT(visible(back, 580, 360));
    Pixmap resized = XCompositeNameWindowPixmap(d, back);
    paint(back, 0, 580, 360, 0x204080);
    CHECK(rgb(resized, 120, 90) == 0x204080);
    CHECK(rgb(layer, 120, 90) == 0x315579);
    XFreePixmap(d, resized);
    CHECK(rgb(root, 220, 190) == 0x37b35a);
    XFreePixmap(d, layer);
    XMoveWindow(d, front, 350, 230);
    expect(220, 190, 0x204080, 0, "reveal updated contents");
    expect(520, 360, 0x37b35a, 0, "moved window");
    expect(89, 89, 0x162c40, 0, "move exposed wallpaper");
    puts("PASS fully covered pixmaps old #315579 / new #204080, screen #37b35a, revealed #204080");
    Pixmap replacement = wallpaper(background, 0x9260bc);
    expect(89, 89, 0x9260bc, 0, "updated wallpaper");
    XFreePixmap(d, tile);

    XResizeWindow(d, front, 160, 90);
    AWAIT(visible(front, 160, 90));
    paint(front, 0, 160, 90, 0xc13e15);
    expect(430, 275, 0xc13e15, 0, "shrink and repaint");
    expect(520, 360, 0x204080, 0, "clear old bounds");
    XResizeWindow(d, front, 400, 280);
    AWAIT(visible(front, 400, 280));
    paint(front, 0, 400, 280, 0x73bc82);
    expect(720, 475, 0x73bc82, 0, "expanded area");
    XUnmapWindow(d, front);
    expect(430, 275, 0x204080, 0, "hidden window");
    expect(720, 475, 0x9260bc, 0, "hide exposed new wallpaper");
    XMapWindow(d, front);
    AWAIT(visible(front, 400, 280));
    paint(front, 0, 400, 280, 0x2479d3);
    expect(430, 275, 0x2479d3, 0, "remapped window");
    puts("PASS shrink, grow, old bounds, remap and tiled wallpaper updates");
    popup(back);
    shaped_popup();

    CHECK(XTestFakeMotionEvent(d, DefaultScreen(d), 170, 140, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, True, 0));
    CHECK(XTestFakeButtonEvent(d, Button1, False, 0));
    XEvent event;
    AWAIT(XCheckTypedWindowEvent(d, back, ButtonPress, &event));
    CHECK(event.xbutton.x == 70 && event.xbutton.y == 40);
    AWAIT(XCheckTypedWindowEvent(d, back, ButtonRelease, &event));
    expect(430, 275, 0x204080, 0, "raise on click");
    XDestroyWindow(d, back);
    expect(430, 275, 0x2479d3, 0, "destroy raised window");
    XDestroyWindow(d, front);
    expect(430, 275, 0x9260bc, 0, "last window destroyed");
    CHECK(XGetSelectionOwner(d, cm) == owner);
    puts("PASS overlay input passthrough, restacking and destruction");
    previews();
    resize_outline();
    handoff(cm);
    XDeleteProperty(d, root, background);
    XFreePixmap(d, replacement);
    XCloseDisplay(d);
    return 0;
}
