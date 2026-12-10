#!/bin/bash
# What a client's own window shape must get from the desktop — the shapes Steam, Chrome and every GTK4/libadwaita or
# Electron window are (rounds 76 and 79):
#
#   a) a transparent popup is composited, not a black rectangle. Steam's notification toasts are exactly this shape:
#      steamclient's CCompositorGLThread creates them as SDL_WINDOW_TRANSPARENT windows (webhelper.txt: "Adding
#      SDL_WINDOW_TRANSPARENT", "mode: OpenGL window: 0x…"), i.e. a 32-bit visual, no decorations, _NET_WM_STATE_ABOVE,
#      and _NET_WM_BYPASS_COMPOSITOR=1. A window like that which nothing composites shows as an opaque black box: a
#      32-bit window is drawn uncomposited from its raw pixels, and its transparent parts are then black. The item reads
#      the window's OWN pixels as well, so a popup whose drawing never reached the window is named as that and not blamed
#      on the compositor. Transparency needs three things and each is measured on its own, so a FAIL names the layer: a
#      depth-32 visual whose RENDER format has an alpha channel (the server's visuals), a server that blends an alpha
#      source over an opaque destination (the compositor's own path, done here by hand), and a compositor that paints the
#      window with that alpha instead of as an opaque one (the screen). An opaque pixel is the same in all three, which
#      is why every one of these items passed while the phone still showed the popup as its raw pixels.
#   b) a window without WM decorations can be dragged, resized, maximized and made fullscreen through the EWMH requests
#      such a window makes. A client-side-decorated window (Steam, Chrome without "Use system title bar", GTK4,
#      Electron) draws its own title bar and asks the window manager to move it (_NET_WM_MOVERESIZE) and to change its
#      state (_NET_WM_STATE FULLSCREEN/MAXIMIZED). If those requests are lost, the window cannot be dragged and cannot go
#      fullscreen — the round 79 report.
#   c) a window that asks for no decorations gets none (the second title bar of round 76).
#
# Runs in the desktop's own terminal (it needs the desktop's display, and gcc, which all.sh installs). Prints
# PASS/FAIL/NOTE per item and exits non-zero on a FAIL. It installs nothing and changes no setting.
#
#   linux/check/steamui-check.sh          # all of the above, plus what the Steam windows say about themselves
#   XDESK_CHECK_GATE=1 ...                # all.sh: a missing test tool is a FAIL, not a NOTE
set -u
gate=${XDESK_CHECK_GATE:-0}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
fails=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; fails=$((fails + 1)); }
note() { echo "NOTE $*"; }

# ---- the probe: a toast-shaped ARGB window, the pixels a user would see, and who owns the compositing selection ---
cat >"$work/probe.c" <<'PROBE'
/* One file, four jobs, because a desktop check builds it on the machine under test:

 *   probe toast        create the window Steam's toasts are (what sdl3 makes of SDL_WINDOW_TRANSPARENT | BORDERLESS |
 *                      ALWAYS_ON_TOP) and draw into it: a transparent rim, an opaque dark fill, a translucent red block, an
 *                      opaque white block. The rim is what says whether the window's alpha reaches the screen: it shows
 *                      the desktop through it or it does not
 *   probe visual       the depth-32 visual and what the server says about its alpha (the RENDER format's alpha mask)
 *   probe read X Y …   print what the screen shows at those points: a compositing manager paints into its overlay
 *                      window, so its pixels are what a user sees (the root window's are not, once windows are
 *                      redirected)
 *   probe own X Y …    print the window's own pixels (PROBE_WINDOW names it, coordinates are window-relative): what the
 *                      client drew, which is what a compositor reads — so an empty window and a compositor that draws
 *                      nothing are told apart
 *   probe pixmap WIN   the path a compositor takes for a window: XCompositeNameWindowPixmap, a Render picture of its
 *                      visual, and a PictOpOver composite of it onto a 24-bit pixmap; prints the pixels that result
 *   probe damage       create the toast-shaped window, select DamageNotify on it, draw into it, and print how many damage
 *                      events arrived: a compositor repaints a window only when its drawing damages it
 *   probe cm           print the owner of _NET_WM_CM_<screen>, the selection a compositing manager holds, or 0
 */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <GL/glx.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define W 354
#define H 88

/* The window Steam's toasts are: a 32-bit visual, no decorations, type NORMAL, ABOVE, and SDL's bypass hint, mapped and
 * waiting to be drawn into. `backdrop` also maps an opaque window of the probe's own behind it — a *managed* one, because
 * what is behind a popup on a real desktop is a window: a window manager keeps an override-redirect window above the
 * windows it manages, so such a backdrop ends up over the terminal the check was started from, and the item then measures
 * that terminal instead of itself. Mapped first and not ABOVE, it stays under the popup (which is ABOVE) and over the rest.
 * The check reads its colour below the popup, so "what is behind the translucent block" is known on any desktop. */
static Window
popup_window (Display *d, int s, XVisualInfo *vi, int backdrop)
{
    if (!XMatchVisualInfo (d, s, 32, TrueColor, vi))
    {
        printf ("novisual\n");
        return None;
    }
    Window root = RootWindow (d, s);
    struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; }
        mwm = { (1L << 1), 0, 0, 0, 0 };

    if (backdrop)
    {
        XSetWindowAttributes ba;
        memset (&ba, 0, sizeof ba);
        ba.background_pixel = 0x204080;
        ba.event_mask = ExposureMask;
        Window back = XCreateWindow (d, root, 400 - 30, 400 - 30, W + 60, H + 60, 0, DefaultDepth (d, s),
                                     InputOutput, DefaultVisual (d, s), CWBackPixel | CWEventMask, &ba);
        XStoreName (d, back, "argb-probe-backdrop");
        XClassHint bch = { "argb-probe", "ArgbProbe" };
        XSetClassHint (d, back, &bch);
        XSizeHints bsh;
        memset (&bsh, 0, sizeof bsh);
        bsh.flags = USPosition | PPosition;
        bsh.x = 400 - 30;
        bsh.y = 400 - 30;
        XSetWMNormalHints (d, back, &bsh);
        Atom motif = XInternAtom (d, "_MOTIF_WM_HINTS", False);
        XChangeProperty (d, back, motif, motif, 32, PropModeReplace, (unsigned char *) &mwm, 5);
        XMapWindow (d, back);
    }

    Colormap cm = XCreateColormap (d, root, vi->visual, AllocNone);
    XSetWindowAttributes a;
    memset (&a, 0, sizeof a);
    a.colormap = cm;
    a.background_pixel = 0;
    a.border_pixel = 0;                       /* a non-default visual needs an explicit one */
    a.override_redirect = False;
    a.event_mask = ExposureMask;
    Window win = XCreateWindow (d, root, 400, 400, W, H, 0, 32, InputOutput, vi->visual,
                                CWColormap | CWBackPixel | CWBorderPixel | CWOverrideRedirect | CWEventMask, &a);
    XStoreName (d, win, "argb-probe");
    XClassHint ch = { "argb-probe", "ArgbProbe" };   /* not a "steam" class: the last item looks for Steam's windows */
    XSetClassHint (d, win, &ch);
    XSizeHints sh;
    memset (&sh, 0, sizeof sh);
    sh.flags = USPosition | PPosition;
    sh.x = 400;
    sh.y = 400;
    XSetWMNormalHints (d, win, &sh);

    /* What sdl3's X11 driver sets for SDL_WINDOW_TRANSPARENT | BORDERLESS | ALWAYS_ON_TOP. */
    Atom motif = XInternAtom (d, "_MOTIF_WM_HINTS", False);
    XChangeProperty (d, win, motif, motif, 32, PropModeReplace, (unsigned char *) &mwm, 5);
    Atom type = XInternAtom (d, "_NET_WM_WINDOW_TYPE", False);
    Atom normal = XInternAtom (d, "_NET_WM_WINDOW_TYPE_NORMAL", False);
    XChangeProperty (d, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *) &normal, 1);
    Atom state = XInternAtom (d, "_NET_WM_STATE", False);
    Atom states[2] = { XInternAtom (d, "_NET_WM_STATE_ABOVE", False),
                       XInternAtom (d, "_NET_WM_STATE_SKIP_TASKBAR", False) };
    XChangeProperty (d, win, state, XA_ATOM, 32, PropModeReplace, (unsigned char *) states, 2);
    Atom bypass = XInternAtom (d, "_NET_WM_BYPASS_COMPOSITOR", False);
    unsigned long one = 1;
    XChangeProperty (d, win, bypass, XA_CARDINAL, 32, PropModeReplace, (unsigned char *) &one, 1);

    XMapWindow (d, win);
    XSync (d, False);
    return win;
}

/* What the popup draws: premultiplied, which is what Render composites. A transparent rim (8 px), an opaque #404040 fill,
 * a half-transparent red block over it, an opaque white block. The fills go into an off-screen picture of the same format,
 * which is then copied to the window in one request: a reader of the window (a compositor, this check) never sees half a
 * frame.
 *
 * The rim is the measurement: a 32-bit window drawn without its alpha shows its own pixels there, and a fully transparent
 * premultiplied pixel is (0,0,0,0) — black. A composited one shows whatever the desktop has behind the popup. So "does the
 * popup show the desktop through its transparent parts" is answered by comparing the rim with the desktop just beside the
 * popup, which needs to know nothing about that desktop. */
static Pixmap popup_frame_pm;
static Picture popup_frame, popup_target;

static void
popup_setup (Display *d, Window win, XVisualInfo *vi)
{
    XRenderPictFormat *fmt = XRenderFindVisualFormat (d, vi->visual);
    if (!fmt)
        return;
    XRenderColor clear = { 0x0000, 0x0000, 0x0000, 0x0000 };
    XRenderColor dark  = { 0x4040, 0x4040, 0x4040, 0xffff };
    XRenderColor red   = { 0x8000, 0x0000, 0x0000, 0x8000 };
    XRenderColor white = { 0xffff, 0xffff, 0xffff, 0xffff };
    popup_frame_pm = XCreatePixmap (d, win, W, H, 32);
    popup_frame = XRenderCreatePicture (d, popup_frame_pm, fmt, 0, NULL);
    popup_target = XRenderCreatePicture (d, win, fmt, 0, NULL);
    XRenderFillRectangle (d, PictOpSrc, popup_frame, &clear, 0, 0, W, H);
    XRenderFillRectangle (d, PictOpSrc, popup_frame, &dark, 8, 8, W - 16, H - 16);
    XRenderFillRectangle (d, PictOpSrc, popup_frame, &red, 16, 16, W - 32, H - 32);
    XRenderFillRectangle (d, PictOpSrc, popup_frame, &white, 24, 24, 120, 40);
}

static void
popup_draw (Display *d)
{
    if (popup_target == None)
        return;
    XRenderComposite (d, PictOpSrc, popup_frame, None, popup_target, 0, 0, 0, 0, 0, 0, W, H);
    XSync (d, False);
}

static Window toast (Display *d, int s) {
    XVisualInfo vi;
    Window win = popup_window (d, s, &vi, True);
    if (win == None)
        return None;
    /* Draw again and again while the check reads: a real client redraws too, and it removes any question of a read that
     * came before the window manager had redirected the window. */
    int ticks = (getenv("PROBE_SLEEP") ? atoi(getenv("PROBE_SLEEP")) : 10) * 4;
    popup_setup (d, win, &vi);
    popup_draw (d);
    XRenderPictFormat *fmt = XRenderFindVisualFormat (d, vi.visual);
    printf("ok 0x%lx alphaMask 0x%lx\n", win, fmt ? (unsigned long) fmt->direct.alphaMask : 0UL);
    fflush(stdout);
    for (int i = 0; i < ticks; i++) {
        usleep(250000);
        popup_draw (d);
    }
    return win;
}

/* The path a compositing manager takes for a window: name its pixmap, make a Render picture of its visual from that
 * pixmap, and composite that picture over an opaque destination with PictOpOver (what xfwm4's paint_win does). Two
 * pixels are read back: the window's opaque fill, which must survive as it is, and its translucent block, which must come
 * out blended with the destination. A 32-bit window that the server treats as opaque differs in that second pixel and
 * nowhere else — which is why every opaque test can pass while the popup a person sees is a black box.
 *
 * The window a compositor names is the one it redirected: a window manager reparents a client into a frame window and
 * redirects the children of the root, so for a managed client that is its outermost ancestor — naming the client itself
 * is a BadMatch ("not redirected"), which is not a failure of the path. */
static void pixmap_probe (Display *d, int s, const char *id) {
    Window win = (Window) strtoul (id, NULL, 0);
    Window parent, rootret, *children = NULL, named = win;
    unsigned int nchildren = 0;
    while (XQueryTree (d, named, &rootret, &parent, &children, &nchildren)) {
        if (children) { XFree (children); children = NULL; }
        if (parent == rootret || parent == None)
            break;
        named = parent;
    }
    XWindowAttributes attr;
    if (!XGetWindowAttributes (d, named, &attr)) { printf ("nowindow\n"); return; }
    Pixmap pm = XCompositeNameWindowPixmap (d, named);
    if (pm == None) { printf ("noname\n"); return; }
    XRenderPictFormat *fmt = XRenderFindVisualFormat (d, attr.visual);
    if (!fmt) { printf ("noformat\n"); return; }
    Picture src = XRenderCreatePicture (d, pm, fmt, 0, NULL);
    if (src == None) { printf ("nopicture\n"); return; }
    Pixmap dst_pm = XCreatePixmap (d, RootWindow (d, s), W, H, DefaultDepth (d, s));
    Picture dst = XRenderCreatePicture (d, dst_pm, XRenderFindVisualFormat (d, DefaultVisual (d, s)), 0, NULL);
    XRenderColor fill = { 0xdada, 0xdada, 0xdada, 0xffff };   /* what the desktop a toast sits on is: #dadada */
    XRenderFillRectangle (d, PictOpSrc, dst, &fill, 0, 0, W, H);
    XRenderComposite (d, PictOpOver, src, None, dst, 0, 0, 0, 0, 0, 0, W, H);
    XSync (d, False);
    /* (12,44) is the popup's opaque fill and (100,68) its translucent block: the layout popup_setup() paints. */
    int at[2][2] = { { 12, 44 }, { 100, 68 } };
    unsigned long px[2] = { 0, 0 };
    for (int i = 0; i < 2; i++) {
        XImage *img = XGetImage (d, dst_pm, at[i][0], at[i][1], 1, 1, AllPlanes, ZPixmap);
        if (!img) { printf ("noread\n"); return; }
        px[i] = XGetPixel (img, 0, 0);
        XDestroyImage (img);
    }
    printf ("pixmap %02lx%02lx%02lx blend %02lx%02lx%02lx\n",
            (px[0] >> 16) & 0xff, (px[0] >> 8) & 0xff, px[0] & 0xff,
            (px[1] >> 16) & 0xff, (px[1] >> 8) & 0xff, px[1] & 0xff);
}

/* The visual a transparent popup is created with, and what the server says about its alpha. A compositing manager reads
 * a window's transparency from the RENDER format of its visual (xfwm4: format->direct.alphaMask); a depth-32 visual
 * whose format has no alpha mask is, to every client that asks for a transparent window, an opaque one. */
static void visual_probe (Display *d, int s) {
    XVisualInfo vi;
    if (!XMatchVisualInfo (d, s, 32, TrueColor, &vi)) { printf ("novisual\n"); return; }
    XRenderPictFormat *fmt = XRenderFindVisualFormat (d, vi.visual);
    printf ("visual 0x%lx depth %d class %d masks %06lx/%06lx/%06lx", vi.visualid, vi.depth, vi.class,
            vi.red_mask, vi.green_mask, vi.blue_mask);
    if (!fmt) { printf (" format none\n"); return; }
    printf (" format type %d depth %d alphaMask 0x%lx\n", fmt->type, fmt->depth,
            (unsigned long) fmt->direct.alphaMask);
}

/* Whether the server reports damage when a client draws into a 32-bit window: a compositing manager repaints a window
 * only when DamageNotify says its content changed, so a server that reports nothing leaves the window as it was first
 * seen — empty. */
static void damage_probe (Display *d, int s) {
    int ev_base, err_base, n = 0;
    XVisualInfo vi;
    if (!XDamageQueryExtension (d, &ev_base, &err_base)) { printf ("nodamage\n"); return; }
    Window win = popup_window (d, s, &vi, False);
    if (win == None) return;
    Damage damage = XDamageCreate (d, win, XDamageReportRawRectangles);
    XSync (d, False);
    while (XPending (d)) { XEvent e; XNextEvent (d, &e); }        /* drop what mapping produced */
    popup_setup (d, win, &vi);
    popup_draw (d);
    XSync (d, False);
    usleep (300000);
    while (XPending (d)) {
        XEvent e;
        XNextEvent (d, &e);
        if (e.type == ev_base + XDamageNotify) n++;
    }
    printf ("damage %d\n", n);
}


/* A GL client's frames into a 32-bit window: the shape Steam's toast is drawn in (GLX context on a transparent ARGB
 * window, glXSwapBuffers). Reads the window's own pixels back — a compositor would see exactly these — so a GL path
 * that produces nothing shows up here and not in the compositor's output. */
static void gl_probe(Display *d, int s) {
    int attr[] = { GLX_RGBA, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_ALPHA_SIZE, 8,
                   GLX_DOUBLEBUFFER, True, None };
    XVisualInfo *vi = glXChooseVisual(d, s, attr);
    if (!vi) { printf("noglx\n"); return; }
    Window root = RootWindow(d, s);
    Colormap cm = XCreateColormap(d, root, vi->visual, AllocNone);
    XSetWindowAttributes a;
    memset(&a, 0, sizeof a);
    a.colormap = cm;
    a.background_pixel = 0;
    a.border_pixel = 0;
    a.event_mask = ExposureMask;
    Window win = XCreateWindow(d, root, 400, 400, W, H, 0, vi->depth, InputOutput, vi->visual,
                               CWColormap | CWBackPixel | CWBorderPixel | CWEventMask, &a);
    XStoreName(d, win, "glx-probe");
    struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; }
        mwm = { (1L << 1), 0, 0, 0, 0 };
    Atom motif = XInternAtom(d, "_MOTIF_WM_HINTS", False);
    XChangeProperty(d, win, motif, motif, 32, PropModeReplace, (unsigned char *) &mwm, 5);
    XMapWindow(d, win);
    XSync(d, False);

    GLXContext ctx = glXCreateContext(d, vi, NULL, True);
    if (!ctx) { printf("noctx\n"); return; }
    if (!glXMakeCurrent(d, win, ctx)) { printf("nomakecurrent\n"); return; }
    glViewport(0, 0, W, H);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(1.0f, 0.0f, 0.0f, 1.0f);               /* an opaque red square in the middle */
    glBegin(GL_QUADS);
    glVertex2f(-0.5f, -0.5f); glVertex2f(0.5f, -0.5f);
    glVertex2f(0.5f, 0.5f); glVertex2f(-0.5f, 0.5f);
    glEnd();
    glXSwapBuffers(d, win);
    XSync(d, False);
    usleep(200000);

    /* The window's own pixels: the middle (the square) and a corner (transparent). */
    XImage *mid = XGetImage(d, win, W / 2, H / 2, 1, 1, AllPlanes, ZPixmap);
    XImage *edge = XGetImage(d, win, 4, 4, 1, 1, AllPlanes, ZPixmap);
    printf("gl %s %s depth=%d\n",
           mid ? "ok" : "noread", glGetString(GL_RENDERER) ? (const char *) glGetString(GL_RENDERER) : "?", vi->depth);
    if (mid) {
        unsigned long p = XGetPixel(mid, 0, 0);
        printf("centre=%02lx%02lx%02lx\n", (p >> 16) & 0xff, (p >> 8) & 0xff, p & 0xff);
        XDestroyImage(mid);
    }
    if (edge) {
        unsigned long p = XGetPixel(edge, 0, 0);
        printf("edge=%02lx%02lx%02lx\n", (p >> 16) & 0xff, (p >> 8) & 0xff, p & 0xff);
        XDestroyImage(edge);
    }
}

int main(int argc, char **argv) {
    Display *d = XOpenDisplay(NULL);
    if (!d) { printf("nodisplay\n"); return 1; }
    int s = DefaultScreen(d);
    const char *what = argc > 1 ? argv[1] : "toast";
    if (!strcmp(what, "toast")) { toast(d, s); return 0; }
    if (!strcmp(what, "visual")) { visual_probe(d, s); return 0; }
    if (!strcmp(what, "gl")) { gl_probe(d, s); return 0; }
    if (!strcmp(what, "damage")) { damage_probe(d, s); return 0; }
    if (!strcmp(what, "pixmap")) {
        if (argc < 3) { printf ("usage\n"); return 2; }
        pixmap_probe (d, s, argv[2]);
        return 0;
    }
    if (!strcmp(what, "cm")) {
        char name[32];
        snprintf(name, sizeof name, "_NET_WM_CM_S%d", s);
        printf("0x%lx\n", (unsigned long) XGetSelectionOwner(d, XInternAtom(d, name, False)));
        return 0;
    }
    /* read: the compositor's overlay window; own: the window the probe drew into */
    Window target;
    if (!strcmp(what, "own")) {
        target = (Window) strtoul(getenv("PROBE_WINDOW") ? getenv("PROBE_WINDOW") : "0", NULL, 0);
    } else {
        target = XCompositeGetOverlayWindow(d, RootWindow(d, s));
    }
    if (target == None) { printf("none\n"); return 2; }
    for (int i = 2; i + 1 < argc; i += 2) {
        XImage *img = XGetImage(d, target, atoi(argv[i]), atoi(argv[i + 1]), 1, 1, AllPlanes, ZPixmap);
        if (!img) { printf("(%s,%s)=none\n", argv[i], argv[i + 1]); continue; }
        unsigned long px = XGetPixel(img, 0, 0);
        printf("(%s,%s)=%02lx%02lx%02lx\n", argv[i], argv[i + 1],
               (px >> 16) & 0xff, (px >> 8) & 0xff, px & 0xff);
        XDestroyImage(img);
    }
    return 0;
}
PROBE

# ---- the request probe: what a window without WM decorations asks the window manager ---------------------------------
cat >"$work/req.c" <<'REQ'
/* A window that draws its own title bar — _MOTIF_WM_HINTS decorations = 0, type NORMAL, what Steam, Chrome without
 * "Use system title bar", GTK4 and Electron create — and the requests such a window makes:
 *
 *   req move             a drag of its own title area: press button 1, _NET_WM_MOVERESIZE(8, button 1), motion, release
 *   req resize EDGE      the same for a resize (left|right|top|bottom|topleft|topright|bottomleft|bottomright)
 *   req fullscreen       _NET_WM_STATE ADD _NET_WM_STATE_FULLSCREEN
 *   req maximize         _NET_WM_STATE ADD _NET_WM_STATE_MAXIMIZED_VERT/_HORZ
 *   req deliver          does a ClientMessage sent to the ROOT with an event mask reach a client that selected that mask
 *                        there — the delivery every one of the requests above depends on; prints "deliver 1" or "deliver 0"
 *
 * Sent the way the toolkits send them (Chromium ui/ozone/platform/x11/x11_wm_move_loop.cc, GTK3 gdkwindow-x11.c
 * wmspec_moveresize, SDL3 SDL_x11events.c DispatchWindowMove): a ClientMessage to the client's own window, XSendEvent
 * to the ROOT with SubstructureRedirectMask|SubstructureNotifyMask, source indication 1 — after releasing the implicit
 * grab that the button press gave this client, which a window manager needs before it can grab the pointer itself.
 *
 * The press is inside the window, two pixels from the edge it is asked to drag: that is where a toolkit's own resize
 * handle is, and it is the only way the request is the client's own. A press *outside* the window belongs to whichever
 * client is there (on a desktop with Steam and Chrome open, they are), and the implicit grab that press gives *that*
 * client is one the window manager cannot take — its own grab then fails and the request does nothing. A press that
 * reaches nobody at all (the desktop itself) is no better: the window manager has then not seen the press, its clock is
 * older than the press's, and its grab fails with GrabInvalidTime. Either way the round 79 item on the phone was
 * measuring the desktop under the pointer, not the window manager: an empty Xvfb has nothing under the edge, a real
 * desktop always has something.
 *
 * Prints "start WxH+X+Y", where the press went ("press X,Y in the window|outside the window"), who holds the pointer
 * once the client released it and once the window manager has it ("grab ... free|held"), where the pointer actually is
 * after the motions ("pointer X,Y moved|did not move"), "end WxH+X+Y", the states the window manager reports, and one
 * verdict: MOVE ok|no, RESIZE ok|no, FULLSCREEN ok|no, MAXIMIZE ok|no — with the layer named when it is "no".
 * Puts the pointer back where it was.
 */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#ifdef HAVE_XTEST
#include <X11/extensions/XTest.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define W 600
#define H 450

static Display *d;
static Window win, root;
static int px0, py0;               /* where the pointer was before the probe took it */

static void geometry(int *x, int *y, int *w, int *h) {
    Window child, r;
    int rx, ry, gx, gy;
    unsigned gw, gh, bw, depth;
    XGetGeometry(d, win, &r, &gx, &gy, &gw, &gh, &bw, &depth);
    if (!XTranslateCoordinates(d, win, root, 0, 0, &rx, &ry, &child)) { rx = gx; ry = gy; }
    *x = rx; *y = ry; *w = (int) gw; *h = (int) gh;
}

static void send(const char *type, long l0, long l1, long l2, long l3, long l4) {
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = XInternAtom(d, type, False);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = l0;
    ev.xclient.data.l[1] = l1;
    ev.xclient.data.l[2] = l2;
    ev.xclient.data.l[3] = l3;
    ev.xclient.data.l[4] = l4;
    XSendEvent(d, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XSync(d, False);
}

/* Who holds the pointer? A client can only take it if no one holds it, so a grab that succeeds means nobody does: while
 * the window manager is dragging, this is what says its grab is in place and events can reach it. */
static const char *grab_holder(void) {
    int s = XGrabPointer(d, root, False, 0, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    if (s == GrabSuccess) {
        XUngrabPointer(d, CurrentTime);
        XSync(d, False);
        return "free";
    }
    return (s == AlreadyGrabbed) ? "held" : "unavailable";
}

/* Where the pointer is, after the motions: a server that does not move it (XTEST with nothing behind it, a warp that is
 * a no-op) leaves the window manager with no delta to apply, however well its grab works. */
static void pointer_at(int *x, int *y) {
    Window r, c;
    int wx, wy;
    unsigned int m;
    XQueryPointer(d, root, &r, &c, x, y, &wx, &wy, &m);
}

/* Every EWMH request a client makes travels as a ClientMessage to the ROOT window with an event mask on it, which the
 * server delivers to the clients that selected that mask there (the window manager selects SubstructureRedirect). A server
 * that does not deliver such messages leaves every request below silently unanswered, so this is measured on its own: this
 * connection selects SubstructureNotify on the root, a second connection sends a ClientMessage to the root with that mask,
 * and the message either arrives or does not. */
static void deliver_probe (Display *d) {
    Window root = DefaultRootWindow (d);
    Display *d2;
    XEvent ev;
    int got = 0;

    XSelectInput (d, root, SubstructureNotifyMask);
    XSync (d, False);
    d2 = XOpenDisplay (NULL);
    if (!d2) { printf ("nodisplay\n"); return; }
    memset (&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage;
    ev.xclient.window = root;
    ev.xclient.message_type = XInternAtom (d2, "_XDESK_PROBE_DELIVER", False);
    ev.xclient.format = 32;
    XSendEvent (d2, root, False, SubstructureNotifyMask, &ev);
    XSync (d2, False);
    for (int i = 0; i < 20 && !got; i++) {
        usleep (50000);
        while (XPending (d)) {
            XEvent e;
            XNextEvent (d, &e);
            if (e.type == ClientMessage && e.xclient.message_type == ev.xclient.message_type)
                got = 1;
        }
    }
    printf ("deliver %d\n", got);
    XCloseDisplay (d2);
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "move";
    const char *edge = argc > 2 ? argv[2] : "right";
    int x = 200, y = 150, gw, gh, gx, gy;
    Window rr, cc;
    int wx, wy;
    unsigned int mask;
    const char *grab_press = NULL, *grab_request = NULL;   /* who held the pointer at each step, for the verdict */
    int pointer_moved = -1;

    d = XOpenDisplay(NULL);
    if (!d) { printf("nodisplay\n"); return 2; }
    if (!strcmp(what, "deliver")) { deliver_probe(d); return 0; }
    root = DefaultRootWindow(d);
    XQueryPointer(d, root, &rr, &cc, &px0, &py0, &wx, &wy, &mask);

    XSetWindowAttributes a;
    memset(&a, 0, sizeof a);
    a.background_pixel = 0x3050a0;
    a.event_mask = ExposureMask;
    win = XCreateWindow(d, root, x, y, W, H, 0, CopyFromParent, InputOutput, CopyFromParent,
                        CWBackPixel | CWEventMask, &a);
    XStoreName(d, win, "argb-probe-req");
    XClassHint ch = { "argb-probe-req", "ArgbProbeReq" };
    XSetClassHint(d, win, &ch);
    XSizeHints sh;
    memset(&sh, 0, sizeof sh);
    sh.flags = USPosition | PPosition;
    sh.x = x;
    sh.y = y;
    XSetWMNormalHints(d, win, &sh);
    {
        /* Chromium's set_motif_hints, SDL's SetWindowBordered(0), GTK's csd request. */
        struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; }
            mwm = { (1L << 1), 0, 0, 0, 0 };
        Atom motif = XInternAtom(d, "_MOTIF_WM_HINTS", False);
        XChangeProperty(d, win, motif, motif, 32, PropModeReplace, (unsigned char *) &mwm, 5);
    }
    Atom type = XInternAtom(d, "_NET_WM_WINDOW_TYPE", False);
    Atom normal = XInternAtom(d, "_NET_WM_WINDOW_TYPE_NORMAL", False);
    XChangeProperty(d, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *) &normal, 1);
    XMapWindow(d, win);
    XSync(d, False);
    usleep(400000);
    geometry(&gx, &gy, &gw, &gh);
    printf("start %dx%d+%d+%d\n", gw, gh, gx, gy);

    if (!strcmp(what, "move") || !strcmp(what, "resize")) {
#ifdef HAVE_XTEST
        int dir, sx, sy, dx, dy, px, py;
        /* Inside the window, two pixels from the edge being dragged: a toolkit's own resize handle is there, and the
         * press has to be this client's own. */
        int l = gx + 2, r = gx + gw - 3, t = gy + 2, b = gy + gh - 3;
        int cx = gx + gw / 2, cy = gy + gh / 2;
        /* The direction numbers are EWMH's (_NET_WM_MOVERESIZE_SIZE_*): 0 top-left, 1 top, 2 top-right, 3 right,
         * 4 bottom-right, 5 bottom, 6 bottom-left, 7 left, 8 move. */
        if (!strcmp(what, "move"))           { dir = 8; sx = gx + 100; sy = gy + 15; dx = 140; dy = 90; }
        else if (!strcmp(edge, "left"))      { dir = 7; sx = l;  sy = cy; dx = -80; dy = 0; }
        else if (!strcmp(edge, "right"))     { dir = 3; sx = r;  sy = cy; dx = 80;  dy = 0; }
        else if (!strcmp(edge, "top"))       { dir = 1; sx = cx; sy = t;  dx = 0;   dy = -60; }
        else if (!strcmp(edge, "bottom"))    { dir = 5; sx = cx; sy = b;  dx = 0;   dy = 60; }
        else if (!strcmp(edge, "topleft"))   { dir = 0; sx = l;  sy = t;  dx = -60; dy = -60; }
        else if (!strcmp(edge, "topright"))  { dir = 2; sx = r;  sy = t;  dx = 60;  dy = -60; }
        else if (!strcmp(edge, "bottomleft")){ dir = 6; sx = l;  sy = b;  dx = -60; dy = 60; }
        else                                 { dir = 4; sx = r;  sy = b;  dx = 60;  dy = 60; }

        XTestFakeMotionEvent(d, DefaultScreen(d), sx, sy, CurrentTime);
        XSync(d, False);
        usleep(80000);
        printf("press %d,%d%s\n", sx, sy,
               (sx >= gx && sx < gx + gw && sy >= gy && sy < gy + gh) ? " in the window" : " outside the window");
        XTestFakeButtonEvent(d, 1, True, CurrentTime);
        XSync(d, False);
        usleep(80000);
        XUngrabPointer(d, CurrentTime);      /* the implicit grab from that press: GTK, Chromium and SDL all do this */
        XSync(d, False);
        grab_press = grab_holder();
        printf("grab after the client released it: %s\n", grab_press);
        send("_NET_WM_MOVERESIZE", sx, sy, dir, 1, 1);
        usleep(300000);                      /* the window manager takes the pointer over here */
        grab_request = grab_holder();
        printf("grab once the window manager drags: %s\n", grab_request);
        XTestFakeMotionEvent(d, DefaultScreen(d), sx + dx / 2, sy + dy / 2, CurrentTime);
        XSync(d, False);
        usleep(150000);
        XTestFakeMotionEvent(d, DefaultScreen(d), sx + dx, sy + dy, CurrentTime);
        XSync(d, False);
        usleep(150000);
        pointer_at(&px, &py);
        pointer_moved = (px != sx || py != sy);
        printf("pointer %d,%d %s\n", px, py, pointer_moved ? "moved" : "did not move");
        XTestFakeButtonEvent(d, 1, False, CurrentTime);
        XSync(d, False);
        usleep(400000);
#else
        printf("noxtest\n");
        return 3;
#endif
    } else if (!strcmp(what, "fullscreen")) {
        send("_NET_WM_STATE", 1, XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False), 0, 1, 0);
        usleep(700000);
    } else if (!strcmp(what, "maximize")) {
        send("_NET_WM_STATE", 1, XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_VERT", False),
             XInternAtom(d, "_NET_WM_STATE_MAXIMIZED_HORZ", False), 1, 0);
        usleep(700000);
    } else {
        fprintf(stderr, "unknown request %s\n", what);
        return 2;
    }

    {
        int nx, ny, nw, nh;
        geometry(&nx, &ny, &nw, &nh);
        printf("end %dx%d+%d+%d\n", nw, nh, nx, ny);

        Atom t; int f; unsigned long n, left; unsigned char *data = NULL;
        if (XGetWindowProperty(d, win, XInternAtom(d, "_NET_WM_STATE", False), 0, 16, False, XA_ATOM,
                               &t, &f, &n, &left, &data) == Success && data) {
            printf("states");
            for (unsigned long i = 0; i < n; i++) {
                char *nm = XGetAtomName(d, ((Atom *) data)[i]);
                if (nm) { printf(" %s", nm); XFree(nm); }
            }
            printf("\n");
            XFree(data);
        }
        if (!strcmp(what, "move") || !strcmp(what, "resize")) {
            int done = !strcmp(what, "move") ? (nx != gx || ny != gy) : (nw != gw || nh != gh);
            /* Which layer left it undone, in the order the steps happen: the pointer never became the window
             * manager's (some client still held the press), the server never moved it, or the manager had both and
             * did nothing with them. */
            const char *why = "";
            if (!done && grab_press && strcmp(grab_press, "free") != 0)
                why = ": the pointer was still held when the request was sent — nobody released the press grab, so "
                      "the window manager's own grab could not take over";
            else if (!done && grab_request && strcmp(grab_request, "held") != 0)
                why = ": the window manager never took the pointer";
            else if (!done && pointer_moved == 0)
                why = ": the window manager took the pointer and the server never moved it";
            else if (!done)
                why = ": the window manager had the pointer, the pointer moved, and nothing followed";
            printf("%s %s%s\n", strcmp(what, "move") ? "RESIZE" : "MOVE", done ? "ok" : "no", why);
        }
        else if (!strcmp(what, "fullscreen")) {
            int sw = DisplayWidth(d, DefaultScreen(d)), sh = DisplayHeight(d, DefaultScreen(d));
            printf("FULLSCREEN %s\n", (nw >= sw - 8 && nh >= sh - 8) ? "ok" : "no");
        } else
            printf("MAXIMIZE %s\n", (nw > gw || nh > gh) ? "ok" : "no");
    }

#ifdef HAVE_XTEST
    XTestFakeMotionEvent(d, DefaultScreen(d), px0, py0, CurrentTime);
    XSync(d, False);
#endif
    XCloseDisplay(d);
    return 0;
}
REQ

if ! command -v gcc >/dev/null 2>&1; then
    if [ "$gate" = 1 ]; then fail "gcc is missing: the window-shape tests did not run"; else
        note "gcc is missing: the window-shape tests need it (sudo apt install gcc)"
    fi
    probe=
elif ! gcc -O2 -o "$work/probe" "$work/probe.c" -lX11 -lXrender -lXcomposite -lXdamage -lGL 2>"$work/cc.log"; then
    fail "the probe did not build: $(tail -2 "$work/cc.log" | tr '\n' ' ')"
    probe=
else
    probe="$work/probe"
fi
req=
if [ -n "$probe" ]; then
    if gcc -O2 -DHAVE_XTEST -o "$work/req" "$work/req.c" -lX11 -lXtst 2>"$work/cc-req.log"; then
        req="$work/req"
    elif gcc -O2 -o "$work/req" "$work/req.c" -lX11 2>>"$work/cc-req.log"; then
        req="$work/req"          # without XTest the state requests still run; the drag reports that it could not press
        note "libxtst is missing, so the drag and resize tests cannot press a mouse button (apt install libxtst-dev)"
    else
        note "the request probe did not build: $(tail -2 "$work/cc-req.log" | tr '\n' ' ')"
    fi
fi

# ---- 1. is anything compositing? -------------------------------------------------------------------------------
if [ -n "$probe" ]; then
    owner=$("$probe" cm 2>/dev/null)
    wm_id=$(xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | sed -n 's/.*# *\(0x[0-9a-f]*\).*/\1/p')
    wm_name=$(xprop -id "$wm_id" _NET_WM_NAME 2>/dev/null | sed -n 's/.*= "\(.*\)"/\1/p')
    if [ "${owner:-0}" != "0x0" ] && [ "${owner#0x}" != "$owner" ]; then
        compositing=yes
        pass "a compositing manager is running (${wm_name:-the window manager} owns _NET_WM_CM_S0: $owner)"
    else
        compositing=no
        fail "no compositing manager holds _NET_WM_CM_S0: every transparent window is drawn from its raw pixels, and
     a 32-bit window (Steam's toasts) is then an opaque black box"
    fi
fi

# ---- 2. the visual a transparent popup needs -------------------------------------------------------------------
# A depth-32 window is transparent only if the RENDER format of its visual carries the alpha channel: that mask is what
# a compositing manager reads (xfwm4: format->direct.alphaMask), and a visual that says "no alpha" makes every client's
# transparent window opaque, whatever the client draws into it. The depth alone is not the answer, so this asks the same
# call the window manager makes rather than counting depth lines in xdpyinfo (a depth can exist with no visual on it).
if [ -n "$probe" ]; then
    out=$("$probe" visual 2>&1)
    case $out in
        novisual)
            fail "the server offers no depth-32 TrueColor visual: no client can make a transparent window, so every
     transparent popup (Steam's toasts, Chrome's shadows, GTK4's menus) is drawn as an opaque box" ;;
        *"format none")
            fail "the 32-bit visual has no RENDER format: no compositing manager can read an alpha channel from it" ;;
        *"alphaMask 0x"*)
            alpha=$(printf '%s' "$out" | sed -n 's/.*alphaMask \(0x[0-9a-f]*\).*/\1/p')
            if [ "${alpha:-0x0}" = "0x0" ]; then
                fail "the server's depth-32 visual declares no alpha channel ($out): a compositing manager reads a
     window's transparency from that mask, so every transparent window is composited as an opaque one — Steam's toasts
     are opaque boxes for this reason, not because a compositor is missing"
            else
                pass "the server offers a 32-bit visual whose RENDER format has an alpha channel ($out)"
            fi ;;
        *) fail "the 32-bit visual could not be read: $out" ;;
    esac
fi

# ---- 3. the shape itself: a transparent popup must be composited onto what is behind it -------------------------
if [ -n "$probe" ]; then
    PROBE_SLEEP=20 "$probe" toast >"$work/toast.log" 2>&1 &
    toast_pid=$!
    sleep 3
    read -r answer win _ < <(sed -n '1p' "$work/toast.log")   # ok <window> alphaMask
    case $answer in
        ok)
            # Where the window actually is (a WM may move it, and a title bar of the user's own rule may sit above it).
            # The probe's layout (popup_setup()): an 8 px transparent rim, an opaque #404040 fill, a half-transparent red
            # block over it, an opaque white block; behind all of it an opaque backdrop window of the probe's own, 30 px
            # larger on every side. The rim is what answers the question a person asks — does the popup show what is
            # behind it through its transparent parts — and the backdrop is read below the popup, so the answer does not
            # depend on what the desktop happens to hold there. A window drawn without its alpha shows its own pixels in
            # the rim instead, and a fully transparent premultiplied pixel is (0,0,0,0): black.
            geom=$(xwininfo -id "$win" 2>/dev/null)
            ax=$(printf '%s\n' "$geom" | sed -n 's/^  Absolute upper-left X: *\([0-9-]*\).*/\1/p')
            ay=$(printf '%s\n' "$geom" | sed -n 's/^  Absolute upper-left Y: *\([0-9-]*\).*/\1/p')
            aw=$(printf '%s\n' "$geom" | sed -n 's/^  Width: *\([0-9]*\).*/\1/p')
            ah=$(printf '%s\n' "$geom" | sed -n 's/^  Height: *\([0-9]*\).*/\1/p')
            if [ -z "${ax:-}" ]; then
                note "the probe's window is gone already: judge the popup by eye"
            else
                gx=$((ax + 12));  gy=$((ay + 44))    # the opaque fill
                bx=$((ax + 50));  by=$((ay + 40))    # the opaque white block
                px=$((ax + 100)); py=$((ay + 68))    # the translucent block
                r1x=$((ax + 4));  r1y=$((ay + 84))   # the transparent rim, bottom left
                r2x=$((ax + 300)); r2y=$((ay + 84))  # the transparent rim, bottom right
                cx=$((ax + 150)); cy=$((ay + ${ah:-88} + 15))   # the backdrop, below the popup: what both must show
                own=$(PROBE_WINDOW=$win "$probe" own 12 44 50 40 4 84 2>&1 | tr '\n' ' ')
                owng=$(printf '%s' "$own" | sed -n 's/.*(12,44)=\([0-9a-f]*\).*/\1/p')
                ownw=$(printf '%s' "$own" | sed -n 's/.*(50,40)=\([0-9a-f]*\).*/\1/p')
                if [ "${owng:-}" != "404040" ]; then
                    # A compositor redirects a window and takes its content at some point after it is mapped; read again
                    # before blaming a window that was simply read too early.
                    sleep 0.6
                    own=$(PROBE_WINDOW=$win "$probe" own 12 44 50 40 4 84 2>&1 | tr '\n' ' ')
                    owng=$(printf '%s' "$own" | sed -n 's/.*(12,44)=\([0-9a-f]*\).*/\1/p')
                    ownw=$(printf '%s' "$own" | sed -n 's/.*(50,40)=\([0-9a-f]*\).*/\1/p')
                fi
                ownr=$(printf '%s' "$own" | sed -n 's/.*(4,84)=\([0-9a-f]*\).*/\1/p')
                got=$("$probe" read "$px" "$py" "$gx" "$gy" "$bx" "$by" "$r1x" "$r1y" "$r2x" "$r2y" \
                                     "$cx" "$cy" 2>&1 | tr '\n' ' ')
                blend=$(printf '%s' "$got" | sed -n "s/.*($px,$py)=\([0-9a-f]*\).*/\1/p")
                grey=$(printf '%s' "$got" | sed -n "s/.*($gx,$gy)=\([0-9a-f]*\).*/\1/p")
                white=$(printf '%s' "$got" | sed -n "s/.*($bx,$by)=\([0-9a-f]*\).*/\1/p")
                rim1=$(printf '%s' "$got" | sed -n "s/.*($r1x,$r1y)=\([0-9a-f]*\).*/\1/p")
                rim2=$(printf '%s' "$got" | sed -n "s/.*($r2x,$r2y)=\([0-9a-f]*\).*/\1/p")
                behind=$(printf '%s' "$got" | sed -n "s/.*($cx,$cy)=\([0-9a-f]*\).*/\1/p")
                if [ "${owng:-}" != "404040" ] || [ "${ownw:-}" != "ffffff" ]; then
                    fail "a transparent popup's own pixels are empty (fill #${owng:-none}, opaque block #${ownw:-none},
     want 404040/ffffff): the client's drawing never reached the window, so nothing a compositor reads can show it —
     this is the server's Render path into a 32-bit window, not the compositor"
                elif [ -z "$rim1" ] || [ -z "$behind" ]; then
                    note "the compositor's overlay window could not be read ($got): judge the popup by eye"
                elif [ "$grey" != "404040" ] || [ "$white" != "ffffff" ]; then
                    fail "a transparent popup does not show its own content: fill #$grey (want 404040), opaque block
     #$white (want ffffff), its own pixels are #$owng/#$ownw — the compositor paints the window as nothing, or paints
     it below the windows behind it"
                elif [ "$behind" != "204080" ]; then
                    # The probe maps an opaque window of its own behind the popup; this point is on it, 15 px below the
                    # popup. If it is not there, the popup's translucency cannot be measured — say that, instead of
                    # calling whatever is there "what is behind".
                    fail "the probe's own backdrop is not on the screen below the popup at ($cx,$cy): it reads #$behind
     where it is #204080. The window manager moved the popup or the backdrop (the popup is at +$ax+$ay), or the
     compositor does not paint a plain opaque window — the popup's translucency was not measured"
                else
                    popup_rim=$rim1          # what the screen shows in the window's transparent rim
                    popup_rim2=$rim2
                    popup_behind=$behind     # and the backdrop's colour, read where the popup cannot cover it
                    popup_own=${ownr:-}      # the window's own pixel in the rim: what "uncomposited" looks like
                    popup_blend=$blend
                    popup_fill=$grey
                    popup_white=$white
                fi
            fi
            ;;
        novisual) fail "no depth-32 TrueColor visual to create a transparent popup with" ;;
        nodisplay) fail "no display: run this in the desktop's terminal" ;;
        *) fail "the probe did not create its window: $(tr '\n' ' ' <"$work/toast.log")" ;;
    esac
fi

# ---- 3b. the composite path a compositing manager takes, and the damage it repaints on -------------------------
# A compositor paints a window from its named pixmap through a Render picture; and it repaints only when the server reports
# damage on that window. Both are the server's side of compositing, and each fails in its own way: a window whose pixmap
# cannot be named or pictured is never painted (the desktop behind it stays visible), a window whose alpha the server
# drops is painted opaque, and a window that damages nothing keeps the empty picture the compositor first took.
# Steam's toast is where that shows — and the alpha is the part every other item here cannot see, because an opaque pixel
# comes out the same whether the alpha was used or ignored.
if [ -n "$probe" ] && [ -n "${win:-}" ]; then
    out=$("$probe" pixmap "$win" 2>&1)
    case $out in
        *"pixmap 404040 blend "*)
            # The destination is #dadada and the block is premultiplied (0x80,0,0,0x8000): 128 + 127*218/255 = 236 (#ec),
            # 127*218/255 = 108 (#6c). A blended block is #ec6c6c; a block whose alpha was dropped is its own #800000.
            blendpx=${out##*blend }
            er=$((128 + 127 * 218 / 255)); eg=$((127 * 218 / 255))
            br=$((16#${blendpx:0:2})); bg=$((16#${blendpx:2:2})); bb=$((16#${blendpx:4:2}))
            dr=$((br - er)); dg=$((bg - eg)); db=$((bb - eg))
            [ "$dr" -lt 0 ] && dr=$((-dr)); [ "$dg" -lt 0 ] && dg=$((-dg)); [ "$db" -lt 0 ] && db=$((-db))
            if [ "$dr" -le 10 ] && [ "$dg" -le 10 ] && [ "$db" -le 10 ]; then
                blendpath=ok
                pass "the compositor's path to a 32-bit window carries its content and its alpha
     (XCompositeNameWindowPixmap + XRenderCreatePicture + PictOpOver: fill #404040, translucent block #$blendpx over
     #dadada, want #ec6c6c)"
            else
                fail "the compositor's path to a 32-bit window drops its alpha: its translucent block comes out #$blendpx
     where compositing it over the destination #dadada gives #ec6c6c, so the alpha is lost in the server's composite of a
     32-bit picture (RENDER — on this machine glamor on the driver above), not in the window manager: no compositing
     manager on this server can draw a transparent window, and Steam's toasts are opaque boxes for that reason"
            fi ;;
        *"pixmap "*)
            fail "a 32-bit window's content does not survive the compositor's own path ($out, want 404040 on a #dadada
     destination): XCompositeNameWindowPixmap + XRenderCreatePicture + PictOpOver lose it, so a compositing manager
     paints that window as nothing at all" ;;
        nowindow)
            note "the toast probe's window is gone already: the compositor's path was not measured" ;;
        *)
            fail "the compositor's path to a 32-bit window fails at $(printf '%s' "$out" | tr '\n' ' ')" ;;
    esac

    out=$("$probe" damage 2>&1)
    case $out in
        "damage 0")
            fail "the server reports no damage when a client draws into a 32-bit window: a compositing manager repaints
     a window only on damage, so it keeps showing the empty window it first saw — the popup's content exists and never
     reaches the screen" ;;
        "damage "*)
            pass "the server reports damage on a 32-bit window, so the compositor repaints it (${out#damage } events)" ;;
        nodamage)
            note "the server has no Damage extension: no compositing manager can work" ;;
        *)
            note "the damage probe printed: $(printf '%s' "$out" | tr '\n' ' ')" ;;
    esac
    # The window the compositor paints is the frame the window manager put around the popup; for an ARGB client that frame
    # has to be 32-bit too (xfwm4 creates it with the client's visual), or the alpha is lost before the compositor sees it.
    frame=$(xwininfo -tree -id "$win" 2>/dev/null | sed -n 's/.*Parent window id: \(0x[0-9a-f]*\).*/\1/p' | head -1)
    if [ -n "${frame:-}" ]; then
        fgeom=$(xwininfo -id "$frame" 2>/dev/null)
        fdepth=$(printf '%s\n' "$fgeom" | sed -n 's/^  Depth: *\([0-9]*\).*/\1/p')
        fw=$(printf '%s\n' "$fgeom" | sed -n 's/^  Width: *\([0-9]*\).*/\1/p')
        fh=$(printf '%s\n' "$fgeom" | sed -n 's/^  Height: *\([0-9]*\).*/\1/p')
        fx=$(printf '%s\n' "$fgeom" | sed -n 's/^  Absolute upper-left X: *\([0-9-]*\).*/\1/p')
        fy=$(printf '%s\n' "$fgeom" | sed -n 's/^  Absolute upper-left Y: *\([0-9-]*\).*/\1/p')
        note "the window manager's frame around the popup is $frame, depth $fdepth (32 means it kept the popup's alpha):
     ${fw}x${fh}+$fx+$fy around a ${aw:-354}x${ah:-88} popup at +$ax+$ay (a bigger frame is a title bar or a border)"
    fi

    # ---- the verdict on a), with the layer named ---------------------------------------------------------------
    # Three things are known by now: what the window holds (its own pixels, the rim's among them), what the compositor's
    # own path makes of it (the composite above, alpha included), and what the screen shows in the window's transparent
    # rim against the backdrop the probe put behind it. A rim that shows the window's own pixel is a popup whose alpha was
    # dropped; whether that happened in the server's composite or in the compositor's decision is the difference between
    # the two items above. The translucent block's blend is checked as well, since it is the pixel Steam's toast loses.
    if [ -n "${popup_rim:-}" ]; then
        b=$((16#${popup_behind:0:2})); bg=$((16#${popup_behind:2:2})); bb=$((16#${popup_behind:4:2}))
        er=$((128 + 127 * b / 255)); eg=$((127 * bg / 255)); eb=$((127 * bb / 255))
        want=$(printf '%02x%02x%02x' "$er" "$eg" "$eb")
        if [ "$popup_rim" = "${popup_behind}" ] && [ "${popup_rim2:-}" = "${popup_behind}" ]; then
            note_blend=""
            if [ -n "${popup_blend:-}" ]; then
                br=$((16#${popup_blend:0:2})); bg2=$((16#${popup_blend:2:2})); bb2=$((16#${popup_blend:4:2}))
                dr=$((br - er)); dg=$((bg2 - eg)); db=$((bb2 - eb))
                [ "$dr" -lt 0 ] && dr=$((-dr)); [ "$dg" -lt 0 ] && dg=$((-dg)); [ "$db" -lt 0 ] && db=$((-db))
                [ "$dr" -le 10 ] && [ "$dg" -le 10 ] && [ "$db" -le 10 ] ||
                    note_blend=" (its translucent block reads #$popup_blend there, where the blend is #$want — the rim is
     composited, that block is worth a look by eye)"
            fi
            pass "a transparent popup is composited: its transparent rim shows the #$popup_behind behind it, its
     translucent block reads #${popup_blend:-?} over it (want #$want), fill #${popup_fill:-?}, opaque
     #${popup_white:-?}$note_blend"
        elif [ "$popup_rim" = "${popup_own:-none}" ] || [ "${popup_rim2:-}" = "${popup_own:-none}" ]; then
            if [ "${compositing:-no}" = no ]; then
                fail "a transparent popup is drawn uncomposited: its transparent rim shows the window's own pixel
     #$popup_own (a fully transparent pixel, black) where the backdrop behind it is #$popup_behind — nothing is painting
     the screen (the first item: no compositing manager holds _NET_WM_CM_S0)"
            elif [ "${blendpath:-}" = ok ]; then
                fail "a transparent popup is drawn without its alpha: its transparent rim is #$popup_own (black) where the
     backdrop behind it is #$popup_behind, so the window's alpha is ignored on its way to the screen. The server blends
     correctly (the compositor's own path, above), so this is the window manager painting a 32-bit window as an opaque
     one — and a Steam toast drawn that way is a black box"
            else
                fail "a transparent popup is drawn without its alpha: its transparent rim is #$popup_own where the
     backdrop behind it is #$popup_behind, and the compositor's own path loses the alpha in the same way — the layer is
     the server's composite of a 32-bit picture (RENDER/glamor), not the window manager's"
            fi
        elif [ "${popup_rim}" = "000000" ]; then
            fail "a transparent popup is a black box: its transparent rim is #000000 where the backdrop behind it is
     #$popup_behind, and so is the box a Steam toast becomes"
        else
            note "a transparent popup's rim reads #$popup_rim / #${popup_rim2:-?} where the backdrop behind it is
     #$popup_behind, and its own pixel there is #${popup_own:-?}: neither composited nor its own pixels — judge the popup
     by eye"
        fi
    fi
    kill "${toast_pid:-0}" 2>/dev/null    # nothing of the probe outlives the items that read it
fi

# ---- 3c. a GL client's frames reaching a 32-bit window ---------------------------------------------------------
# Steam's toast is drawn by a GL composer into a window of this shape; if the frames never arrive, the window keeps
# whatever it was created with and the compositor can only show that.
if [ -n "$probe" ]; then
    out=$("$probe" gl 2>&1)
    case $out in
        *"gl ok"*)
            centre=$(printf '%s' "$out" | sed -n 's/.*centre=\([0-9a-f]*\).*/\1/p')
            edge=$(printf '%s' "$out" | sed -n 's/.*edge=\([0-9a-f]*\).*/\1/p')
            renderer=$(printf '%s' "$out" | sed -n 's/^gl ok \(.*\) depth=[0-9]*$/\1/p')
            cr=${centre:0:2}; cg=${centre:2:2}; cb=${centre:4:2}
            if [ "$((16#${cr:-0}))" -ge 240 ] && [ "$((16#${cg:-ff}))" -le 16 ] && [ "$((16#${cb:-ff}))" -le 16 ] &&
               [ "$edge" = "000000" ]; then
                pass "a GL client's frames reach its 32-bit window ($renderer): centre #$centre, cleared #$edge"
            else
                fail "a GL client's frames do not reach its 32-bit window ($renderer): the square is #${centre:-none}
     (want ff0000-ish) and the cleared corner #${edge:-none} (want 000000)"
            fi
            ;;
        noglx|noctx|nomakecurrent) note "no GLX context on a 32-bit window here ($out): the GL part is unverified" ;;
        nodisplay) fail "no display: run this in the desktop's terminal" ;;
        *) note "the GL probe printed: $(printf '%s' "$out" | tr '\n' ' ')" ;;
    esac
fi

# ---- 4. the requests a window without WM decorations makes -----------------------------------------------------
# Steam's window, Chrome without "Use system title bar", GTK4 and Electron windows draw their own title bar and ask the
# window manager to move them (_NET_WM_MOVERESIZE) and to change their state (_NET_WM_STATE). Each request below is sent
# exactly as those toolkits send it; what the window manager does with it is the verdict.
if [ -n "$req" ]; then
    r=$("$req" deliver 2>&1)
    case $r in
        *"deliver 1"*)
            pass "a ClientMessage sent to the root window reaches a client that selected an event mask there — the path
     every window-manager request takes" ;;
        *"deliver 0"*)
            fail "a ClientMessage sent to the root window with an event mask never reaches a client that selected that
     mask there: every request a client makes to the window manager (move, resize, fullscreen, maximize, activate) is
     silently lost, which is what a window without WM decorations shows first" ;;
        *)
            note "the delivery probe printed: $(printf '%s' "$r" | tr '\n' ' ')" ;;
    esac
    r=$("$req" move 2>&1)
    case $r in
        *"MOVE ok"*) pass "a window that draws its own title bar can be dragged: _NET_WM_MOVERESIZE moved it" ;;
        *"MOVE no"*) fail "a window that draws its own title bar cannot be dragged: _NET_WM_MOVERESIZE did nothing
     ($(printf '%s' "$r" | tr '\n' ' ')) — Steam, Chrome and every Electron window are stuck in place" ;;
        *noxtest*) note "no libxtst, so the drag test could not press a mouse button (apt install libxtst-dev)" ;;
        *) note "the move request printed: $(printf '%s' "$r" | tr '\n' ' ')" ;;
    esac
    bad=
    r=
    for edge in left right top bottom topleft topright bottomleft bottomright; do
        r=$("$req" resize "$edge" 2>&1)
        case $r in
            *"RESIZE ok"*) ;;
            *noxtest*) bad=noxtest; break ;;
            *) bad=$edge; break ;;
        esac
    done
    case $bad in
        "")
            pass "a window that draws its own title bar can be resized by all eight edges: _NET_WM_MOVERESIZE(size)
     changed it" ;;
        noxtest)
            note "no libxtst, so the resize test could not press a mouse button" ;;
        *)
            fail "a window that draws its own title bar cannot be resized by its $bad edge: _NET_WM_MOVERESIZE
     (size) did nothing ($(printf '%s' "$r" | tr '\n' ' '))" ;;
    esac
    r=$("$req" fullscreen 2>&1)
    case $r in
        *"FULLSCREEN ok"*) pass "a window that draws its own title bar goes fullscreen: _NET_WM_STATE_FULLSCREEN" ;;
        *"FULLSCREEN no"*) fail "a window that draws its own title bar cannot go fullscreen: _NET_WM_STATE ADD
     _NET_WM_STATE_FULLSCREEN was ignored ($(printf '%s' "$r" | tr '\n' ' ')) — Chrome's F11 and a video's fullscreen
     button do nothing without the system title bar" ;;
        *) note "the fullscreen request printed: $(printf '%s' "$r" | tr '\n' ' ')" ;;
    esac
    r=$("$req" maximize 2>&1)
    case $r in
        *"MAXIMIZE ok"*) pass "a window that draws its own title bar maximizes: _NET_WM_STATE_MAXIMIZED_*" ;;
        *"MAXIMIZE no"*) fail "a window that draws its own title bar cannot be maximized: _NET_WM_STATE ADD
     _NET_WM_STATE_MAXIMIZED_* was ignored ($(printf '%s' "$r" | tr '\n' ' '))" ;;
        *) note "the maximize request printed: $(printf '%s' "$r" | tr '\n' ' ')" ;;
    esac
fi

# ---- 5. Steam's own windows: did they ask for decorations, and did they get what they asked for? ----------------
list=$(xprop -root _NET_CLIENT_LIST 2>/dev/null | sed -n 's/.*# //p' | tr -d ' ' | tr ',' '\n' | grep '^0x')
steam=0
for id in $list; do
    class=$(xprop -id "$id" WM_CLASS 2>/dev/null | sed -n 's/.*= \(.*\)/\1/p')
    case $class in
        *[Ss]team*) ;;
        *) continue ;;
    esac
    steam=$((steam + 1))
    hints=$(xprop -id "$id" _MOTIF_WM_HINTS 2>/dev/null | sed -n 's/.*= //p')
    decor=$(printf '%s' "$hints" | awk -F', *' '{print $3}')
    top=$(xprop -id "$id" _NET_FRAME_EXTENTS 2>/dev/null | sed -n 's/.*= *\([0-9]*\),.*/\1/p')
    name=$(xprop -id "$id" _NET_WM_NAME 2>/dev/null | sed -n 's/.*= "\(.*\)"/\1/p')
    if [ "$decor" = "0x0" ] && [ "${top:-0}" -gt 0 ]; then
        fail "window $id ($class, \"$name\") asks for no decorations but has a ${top}px frame: that is the second
     title bar"
    elif [ "$decor" = "0x0" ]; then
        pass "window $id ($class, \"$name\") asks for no decorations and has none"
    else
        note "window $id ($class, \"$name\") asks for decorations (_MOTIF_WM_HINTS decorations=${decor:-unset}, frame
     ${top:-0}px): Steam's own \"use system title bar\" setting, not the window manager"
    fi
done
[ "$steam" = 0 ] && note "no Steam window is open: start Steam and run this again for the title-bar item"

# ---- what only eyes can judge ---------------------------------------------------------------------------------
note "a live toast: Steam's own log says when it was created (\"notificationtoasts_N_desktop: Created window: …
     mode: OpenGL\"), in ~/.local/share/Steam/logs/webhelper.txt"

[ "$fails" = 0 ] || { echo "$fails FAIL"; exit 1; }
exit 0
