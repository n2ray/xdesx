/*
 * xdesx: the X windows as contents of the window exchange (DISPLAY.md §1.2, §1.5).
 *
 * Done inside the X server rather than by an X client: the window manager's EWMH properties are read
 * where they are stored, a change is noticed through PropertyStateCallback as it happens (no client,
 * no connection, no polling), and requests to the window manager are delivered the way a pager's
 * SendEvent would be. While the app does not listen (XWindows.nativeSetWanted), the callback only looks for
 * a lost pointer grab (lost-grab.h).
 *
 * To Java (com.termux.x11.XWindows, X server thread):
 *   onWindows(byte[]): one line per managed window, see appendWindow
 *   onIcon(window, width, height, int[] argb): a window's _NET_WM_ICON nearest to 48 px, or 0x0
 */

#pragma clang diagnostic ignored "-Wunknown-pragmas"

#ifdef HAVE_DIX_CONFIG_H
#include <dix-config.h>
#endif

#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <android/log.h>
#include <jni.h>
#include <X11/Xatom.h>
#include <X11/X.h>
#include <X11/Xproto.h>
#include <misc.h>
#include <os.h>
#include <dix.h>
#include <dixstruct.h>
#include <client.h>
#include <windowstr.h>
#include <propertyst.h>
#include <scrnintstr.h>
#include <inputstr.h>
#include <resource.h>
#include <mi.h>

#include "lorie.h"
#include "lost-grab.h"

#define xlog(prio, ...) __android_log_print(ANDROID_LOG_ ## prio, "XdesxWindows", __VA_ARGS__)

/* Window commands, the same numbers as XWindows.java */
#define CMD_ACTIVATE 1
#define CMD_FULLSCREEN_ON 2
#define CMD_FULLSCREEN_OFF 3
#define CMD_CLOSE 4
#define CMD_MAXIMIZE_ON 5
#define CMD_MAXIMIZE_OFF 6
#define CMD_OUTPUT_READY 7
#define CMD_USE_XRENDER 8
#define CMD_TRIM_LAYERS 9

#define FLAG_FULLSCREEN 1
#define FLAG_ACTIVE 2
#define FLAG_HIDDEN 4
/* No window of its own to show as an app: transient for another window (a dialog), a splash, a toolbox */
#define FLAG_AUX 8
#define FLAG_MAXIMIZED 16
/* The program draws its own frame now: a shadow margin around its window (_GTK_FRAME_EXTENTS not all 0) */
#define FLAG_OWN_FRAME 32

#define MAX_TRACKED 256
#define MAX_TEXT 400
#define ICON_WANT 48
#define ICON_MAX 128

static JavaVM *vm;
static jclass xwindowsClass;
static jmethodID onWindowsMethod, onIconMethod;

static Bool wanted, sendAllIcons;
static OsTimerPtr timer;
static Bool scheduled;

static struct { Window id; Bool iconDirty; } tracked[MAX_TRACKED];
static int nTracked;

static Atom aClientList, aActive, aName, aUtf8, aState, aFullscreen, aHidden, aSkipTaskbar, aType, aTypeDock,
        aMaxVert, aMaxHorz, aTypeSplash, aTypeUtility, aTypeToolbar, aTypeMenu,
        aTypeDesktop, aIcon, aPid, aStartupId, aCloseWindow, aGtkFrame;

static Atom atom(const char *name) {
    return MakeAtom(name, strlen(name), TRUE);
}

static JNIEnv *jniEnv(void) {
    JNIEnv *env = NULL;
    if (!vm || (*vm)->GetEnv(vm, (void **) &env, JNI_VERSION_1_6) != JNI_OK)
        return NULL;
    return env;
}

static PropertyPtr prop(WindowPtr w, Atom name) {
    PropertyPtr p = NULL;
    if (dixLookupProperty(&p, w, name, serverClient, DixReadAccess) != Success)
        return NULL;
    return p;
}

#include "finger-hit.h"
static Atom touchFrame,touchButtons,fingerDrag;
static void sendToWindowManager(Window,Atom,CARD32,CARD32,CARD32,CARD32);

static WindowPtr finger_window(Window id) {
    WindowPtr w=NULL;
    return dixLookupWindow(&w,id,serverClient,DixGetAttrAccess)==Success && w->mapped ? w : NULL;
}

static bool finger_contains(WindowPtr w,int x,int y) {
    BoxRec box;
    return finger_rect(x,y,w->drawable.x,w->drawable.y,w->drawable.x+w->drawable.width,
                       w->drawable.y+w->drawable.height) &&
        (!wInputShape(w) || RegionContainsPoint(wInputShape(w),x-w->drawable.x,y-w->drawable.y,&box));
}

/* Root children are front to back. Stop at unrelated content (including
 * override-redirect popups). Don't walk the tree during pointer motion. */
static FingerHit finger_pick(int x,int y,float dp) {
    WindowPtr root=screenInfo.numScreens ? screenInfo.screens[0]->root : NULL;
    if (!root || !touchFrame || !(dp>0 && dp<=16)) return (FingerHit){0};
    for (WindowPtr w=root->firstChild;w;w=w->nextSib) {
        if (!w->mapped) continue;
        bool inside=finger_contains(w,x,y);
        PropertyPtr p=prop(w,touchFrame);
        if (p && p->format==32 && p->type==XA_WINDOW && p->size==1) continue; /* WM grip */
        if (p && p->format==32 && p->type==XA_CARDINAL && p->size==4) {
            CARD32 *a=p->data;
            WindowPtr body=finger_window(a[0]);
            if (body && body->parent==root && body->drawable.x==w->drawable.x &&
                body->drawable.y==w->drawable.y+w->drawable.height && body->drawable.width==w->drawable.width) {
                FingerHit hit=finger_frame(w->drawable.id,x,y,dp,w->drawable.x,w->drawable.y,
                    w->drawable.width,w->drawable.height,body->drawable.y+body->drawable.height,a[1],a[2],a[3]!=0);
                if (hit.kind) {
                    /* The border may be flush with a screen edge. Test
                     * visibility at the last pixel inside the window. */
                    int hx=finger_bound(hit.x,w->drawable.x,w->drawable.x+w->drawable.width-1);
                    int hy=finger_bound(hit.y,w->drawable.y,body->drawable.y+body->drawable.height-1);
                    for (WindowPtr above=root->firstChild;above!=w;above=above->nextSib) {
                        if (!above->mapped || !finger_contains(above,hx,hy)) continue;
                        PropertyPtr grip=prop(above,touchFrame);
                        if (!grip || grip->type!=XA_WINDOW || grip->format!=32 || grip->size!=1 ||
                            *(CARD32*)grip->data!=hit.id) return (FingerHit){0};
                    }
                    return hit;
                }
            }
        }
        if (!inside) continue;
        p=prop(w,touchButtons);
        if (p && p->type==XA_CARDINAL && p->format==32 && p->size<=512 && !(p->size%4))
            return finger_controls(w->drawable.id,x,y,dp,w->drawable.x,w->drawable.y,p->data,p->size);
        break;
    }
    return (FingerHit){0};
}

/* Only the X thread accesses this state. A newer finger or stale target
 * never commits a press to a replacement or to a different button. */
bool lorieFingerTarget(lorieEvent *e) {
    static FingerHit hit;
    static uint32_t serial;
    static Window moving;
    static int x,y;
    static float dp;
    // A drag can leave the viewport. Never lose its terminal event.
    if (!(e->finger.x>=0 && e->finger.x<65536 && e->finger.y>=0 && e->finger.y<65536)) {
        if (e->finger.op<3) return false;
        e->finger.op=5;
        e->finger.x=e->finger.y=0;
    }
    if (!e->finger.op) {
        if (moving) sendToWindowManager(moving,fingerDrag,11,0,0,serial);
        moving=None;
        x=(int)e->finger.x; y=(int)e->finger.y; dp=e->finger.scale; serial=e->finger.serial;
        hit=finger_pick(x,y,dp);
        e->finger.kind=hit.kind;
        return hit.kind!=0;
    }
    if (serial!=e->finger.serial) return false;
    if (e->finger.op>=3) {
        if (moving) sendToWindowManager(moving,fingerDrag,6+e->finger.op,
                    (int)e->finger.x,(int)e->finger.y,serial);
        if (e->finger.op!=3) moving=None;
        return false;
    }
    if (!hit.kind) return false;
    FingerHit now=finger_pick(x,y,dp);
    if (memcmp(&now,&hit,sizeof(hit))) return false;
    if (e->finger.op==1) {
        if ((hit.kind!=FINGER_BUTTON && hit.kind!=FINGER_CONTROL) || !finger_rect((int)e->finger.x,(int)e->finger.y,
                hit.left,hit.top,hit.right,hit.bottom)) return false;
    } else {
        if (e->finger.op!=2 || hit.kind==FINGER_BUTTON || hit.kind==FINGER_CONTROL) return false;
        WindowPtr title=finger_window(hit.id);
        if (!title) return false;
        bool left=hit.x<title->drawable.x+title->drawable.width/2;
        bool top=hit.y<title->drawable.y;
        int direction=hit.kind==FINGER_TITLE ? 8 : hit.kind==FINGER_X ? (left?7:3) :
                      hit.kind==FINGER_Y ? (top?1:5) : top ? (left?0:2) : (left?6:4);
        moving=hit.id;
        sendToWindowManager(moving,fingerDrag,direction,x,y,serial);
        hit.kind=0;
        return false;
    }
    e->finger.x=hit.x; e->finger.y=hit.y;
    hit.kind=0;
    return true;
}

static Bool hasAtom(PropertyPtr p, Atom a) {
    if (!p || p->format != 32)
        return FALSE;
    for (uint32_t i = 0; i < p->size; i++)
        if (((CARD32 *) p->data)[i] == a)
            return TRUE;
    return FALSE;
}

static CARD32 card32(PropertyPtr p, CARD32 fallback) {
    return p && p->format == 32 && p->size >= 1 ? ((CARD32 *) p->data)[0] : fallback;
}

typedef struct { char *data; size_t len, cap; } Buf;

static void put(Buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = (b->cap ? b->cap : 1024);
        while (cap < b->len + n + 1)
            cap *= 2;
        char *d = realloc(b->data, cap);
        if (!d)
            return;
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

/* Text from a property, with the separators of the snapshot (tab, newline, NUL) as spaces */
static void putText(Buf *b, PropertyPtr p, Bool firstOnly) {
    char tmp[MAX_TEXT];
    size_t n = 0;
    if (p && p->format == 8) {
        const char *s = p->data;
        for (uint32_t i = 0; i < p->size && n < sizeof(tmp); i++) {
            char c = s[i];
            if (c == 0 && firstOnly)
                break;
            tmp[n++] = (c == '\t' || c == '\n' || c == '\r' || c == 0) ? ' ' : c;
        }
    }
    put(b, tmp, n);
}

/*
 * id \t _NET_WM_PID \t pid of the client \t flags \t WM_CLASS instance \t WM_CLASS class \t _NET_STARTUP_ID \t title \n
 * Returns FALSE for a window that is no app (dock, desktop, skip taskbar).
 */
static Bool appendWindow(Buf *b, WindowPtr w, Window active) {
    char head[96];
    PropertyPtr state = prop(w, aState), type = prop(w, aType), cls = prop(w, XA_WM_CLASS), name;
    int flags = 0, n;
    pid_t clientPid;

    if (hasAtom(type, aTypeDock) || hasAtom(type, aTypeDesktop) || hasAtom(state, aSkipTaskbar))
        return FALSE;
    if (hasAtom(state, aFullscreen)) flags |= FLAG_FULLSCREEN;
    if (hasAtom(state, aHidden)) flags |= FLAG_HIDDEN;
    if (hasAtom(state, aMaxVert) && hasAtom(state, aMaxHorz)) flags |= FLAG_MAXIMIZED;
    if (hasAtom(type, aTypeSplash) || hasAtom(type, aTypeUtility) || hasAtom(type, aTypeToolbar) || hasAtom(type, aTypeMenu)) {
        flags |= FLAG_AUX;
    } else {
        CARD32 owner = card32(prop(w, XA_WM_TRANSIENT_FOR), None);
        if (owner != None && w->parent && owner != w->drawable.pScreen->root->drawable.id) flags |= FLAG_AUX;
    }
    {
        PropertyPtr frame = prop(w, aGtkFrame);
        if (frame && frame->format == 32)
            for (uint32_t i = 0; i < frame->size && i < 4; i++)
                if (((CARD32 *) frame->data)[i] != 0) flags |= FLAG_OWN_FRAME;
    }
    if (w->drawable.id == active) flags |= FLAG_ACTIVE;
    clientPid = wClient(w) ? GetClientPid(wClient(w)) : -1;
    n = snprintf(head, sizeof(head), "%u\t%d\t%d\t%d\t", (unsigned) w->drawable.id,
                 (int) card32(prop(w, aPid), 0), (int) clientPid, flags);
    put(b, head, n);

    /* WM_CLASS is "instance\0class\0" */
    if (cls && cls->format == 8) {
        const char *s = cls->data;
        size_t first = strnlen(s, cls->size);
        putText(b, cls, TRUE);
        put(b, "\t", 1);
        if (first + 1 < cls->size) {
            PropertyRec rest = *cls;
            rest.data = (char *) s + first + 1;
            rest.size = cls->size - first - 1;
            putText(b, &rest, TRUE);
        }
    } else {
        put(b, "\t", 1);
    }
    put(b, "\t", 1);
    putText(b, prop(w, aStartupId), FALSE);
    put(b, "\t", 1);
    name = prop(w, aName);
    if (!name || !name->size)
        name = prop(w, XA_WM_NAME);
    putText(b, name, FALSE);
    put(b, "\n", 1);
    return TRUE;
}

/* The icon nearest to ICON_WANT px that is not larger than ICON_MAX, as ARGB; 0x0 without one */
static void sendIcon(JNIEnv *env, WindowPtr w) {
    PropertyPtr p = prop(w, aIcon);
    const CARD32 *d = p && p->format == 32 ? p->data : NULL;
    size_t size = d ? p->size : 0, i = 0, best = 0;
    CARD32 bw = 0, bh = 0;
    jintArray pixels;

    while (i + 2 <= size) {
        CARD32 iw = d[i], ih = d[i + 1];
        if (!iw || !ih || iw > 1024 || ih > 1024 || (size_t) iw * ih > size - i - 2)
            break;
        if (iw <= ICON_MAX && ih <= ICON_MAX) {
            Bool better;
            if (!bw)
                better = TRUE;
            else if (bw >= ICON_WANT)
                better = iw >= ICON_WANT && iw < bw;
            else
                better = iw > bw;
            if (better) {
                best = i;
                bw = iw;
                bh = ih;
            }
        }
        i += 2 + (size_t) iw * ih;
    }

    pixels = (*env)->NewIntArray(env, (jsize) (bw * bh));
    if (!pixels) {
        (*env)->ExceptionClear(env);
        return;
    }
    if (bw)
        (*env)->SetIntArrayRegion(env, pixels, 0, (jsize) (bw * bh), (const jint *) (d + best + 2));
    (*env)->CallStaticVoidMethod(env, xwindowsClass, onIconMethod, (jint) w->drawable.id, (jint) bw, (jint) bh, pixels);
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, pixels);
}

static int trackedIndex(Window id) {
    for (int i = 0; i < nTracked; i++)
        if (tracked[i].id == id)
            return i;
    return -1;
}

static void refresh(void) {
    JNIEnv *env = jniEnv();
    WindowPtr root = screenInfo.numScreens ? screenInfo.screens[0]->root : NULL;
    PropertyPtr list;
    Window active;
    Buf b = { 0 };
    Window ids[MAX_TRACKED];
    Bool iconFor[MAX_TRACKED];
    int n = 0;
    jbyteArray bytes;

    if (!env || !xwindowsClass || !root || !wanted)
        return;
    list = prop(root, aClientList);
    active = card32(prop(root, aActive), None);

    put(&b, "", 0);
    if (list && list->format == 32) {
        for (uint32_t i = 0; i < list->size && n < MAX_TRACKED; i++) {
            WindowPtr w;
            Window id = ((CARD32 *) list->data)[i];
            int t;
            if (dixLookupWindow(&w, id, serverClient, DixGetAttrAccess) != Success)
                continue;
            if (!appendWindow(&b, w, active))
                continue;
            t = trackedIndex(id);
            ids[n] = id;
            iconFor[n] = sendAllIcons || t < 0 || tracked[t].iconDirty;
            n++;
        }
    }
    sendAllIcons = FALSE;
    for (int i = 0; i < n; i++) {
        tracked[i].id = ids[i];
        tracked[i].iconDirty = FALSE;
    }
    nTracked = n;

    bytes = (*env)->NewByteArray(env, (jsize) b.len);
    if (bytes) {
        if (b.len)
            (*env)->SetByteArrayRegion(env, bytes, 0, (jsize) b.len, (const jbyte *) b.data);
        (*env)->CallStaticVoidMethod(env, xwindowsClass, onWindowsMethod, bytes);
        (*env)->DeleteLocalRef(env, bytes);
    }
    (*env)->ExceptionClear(env);
    free(b.data);

    for (int i = 0; i < n; i++) {
        WindowPtr w;
        if (iconFor[i] && dixLookupWindow(&w, ids[i], serverClient, DixGetAttrAccess) == Success)
            sendIcon(env, w);
    }
}

static CARD32 timerFired(OsTimerPtr t, CARD32 now, void *arg) {
    scheduled = FALSE;
    refresh();
    return 0;
}

/* Changes come in bursts (a window maps with a dozen properties): one snapshot for all of them */
static void schedule(void) {
    if (scheduled)
        return;
    scheduled = TRUE;
    timer = TimerSet(timer, 0, 50, timerFired, NULL);
}

static void propertyChanged(CallbackListPtr *list, void *closure, void *data) {
    PropertyStateRec *rec = data;
    Atom a;
    int t;

    if (!rec || !rec->prop || !rec->win)
        return;
    a = rec->prop->propertyName;
    if (a == aClientList && !rec->win->parent)
        lostGrabCheck(prop(rec->win, aClientList));
    if (!wanted)
        return;
    if (!rec->win->parent) {
        if (a == aClientList || a == aActive)
            schedule();
        return;
    }
    if (a != aName && a != XA_WM_NAME && a != aState && a != aIcon && a != XA_WM_CLASS && a != aStartupId && a != aGtkFrame)
        return;
    if ((t = trackedIndex(rec->win->drawable.id)) < 0)
        return;
    if (a == aIcon)
        tracked[t].iconDirty = TRUE;
    schedule();
}

/* What a pager sends: a ClientMessage to the root window, for the window manager (SubstructureRedirect) */
static void sendToWindowManager(Window w, Atom type, CARD32 l0, CARD32 l1, CARD32 l2, CARD32 l3) {
    WindowPtr root = screenInfo.numScreens ? screenInfo.screens[0]->root : NULL;
    xEvent ev;
    if (!root)
        return;
    memset(&ev, 0, sizeof(ev));
    ev.u.u.type = ClientMessage | 0x80; /* sent by SendEvent */
    ev.u.u.detail = 32;
    ev.u.clientMessage.window = w;
    ev.u.clientMessage.u.l.type = type;
    ev.u.clientMessage.u.l.longs0 = (INT32) l0;
    ev.u.clientMessage.u.l.longs1 = (INT32) l1;
    ev.u.clientMessage.u.l.longs2 = (INT32) l2;
    ev.u.clientMessage.u.l.longs3 = (INT32) l3;
    DeliverEventsToWindow(PickPointer(serverClient), root, &ev, 1,
                          SubstructureRedirectMask | SubstructureNotifyMask, NullGrab);
}

/*
 * A menu another program left open (xfdesktop's, right-clicked on the desktop) is an override-redirect window the
 * window manager does not stack: it would stay drawn over the window that is made the content. A menu holds the
 * pointer and the keyboard, so Escape goes to it alone and closes it. Only then, and never to the program the
 * window belongs to: with no such grab the key would go to whatever has the focus.
 */
extern DeviceIntPtr lorieKeyboard;
static void dismissForeignMenu(WindowPtr w) {
    DeviceIntPtr pointer = inputInfo.pointer, keyboard = inputInfo.keyboard;
    GrabPtr pg = pointer ? pointer->deviceGrab.grab : NULL, kg = keyboard ? keyboard->deviceGrab.grab : NULL;
    if (!pg || !kg || !lorieKeyboard)
        return;
    if (CLIENT_ID(pg->resource) != CLIENT_ID(kg->resource) || CLIENT_ID(pg->resource) == CLIENT_ID(w->drawable.id))
        return;
    xlog(INFO, "closing a menu left open by client %d", (int) CLIENT_ID(pg->resource));
    QueueKeyboardEvents(lorieKeyboard, KeyPress, 9); /* Escape */
    QueueKeyboardEvents(lorieKeyboard, KeyRelease, 9);
    mieqProcessInputEvents();
}
/* A request from Java (binder or UI thread), run on the X server thread: see drainRequests */
#define CMD_SET_WANTED 100
typedef struct Command { struct Command *next; Window window; int command; } Command;

static void runCommand(Command *c) {
    WindowPtr w;
    UpdateCurrentTimeIf();
    if (!c->window && c->command >= CMD_OUTPUT_READY && c->command <= CMD_TRIM_LAYERS) {
        /* A view can outlive a session or reconnect to a different X server.
         * Only notify the active layers WM, never the compatibility desktop. */
        WindowPtr root = screenInfo.numScreens ? screenInfo.screens[0]->root : NULL;
        Atom live = atom("_XDESX_LIVE_STATE"), check = atom("_NET_SUPPORTING_WM_CHECK");
        if (!root || !prop(root, live)) return;
        Window owner = card32(prop(root, check), None);
        if (!owner || dixLookupWindow(&w, owner, serverClient, DixGetAttrAccess) != Success ||
            card32(prop(w, check), None) != owner) return;
        PropertyPtr name = prop(w, aName);
        if (!name || name->format != 8 || name->size != 8 || memcmp(name->data, "xdesx-wm", 8)) return;
        sendToWindowManager(root->drawable.id, live,
                            c->command == CMD_USE_XRENDER ? 0 : c->command == CMD_OUTPUT_READY ? 2 : 3,
                            0, 0, 0);
        return;
    }
    if (dixLookupWindow(&w, c->window, serverClient, DixGetAttrAccess) == Success) {
        switch (c->command) {
            case CMD_ACTIVATE:
                dismissForeignMenu(w);
                /* Source 2: a pager, which focus stealing prevention lets through */
                sendToWindowManager(c->window, aActive, 2, currentTime.milliseconds, 0, 0);
                break;
            case CMD_FULLSCREEN_ON:
            case CMD_FULLSCREEN_OFF:
                sendToWindowManager(c->window, aState, c->command == CMD_FULLSCREEN_ON ? 1 : 0, aFullscreen, 0, 2);
                break;
            case CMD_MAXIMIZE_ON:
            case CMD_MAXIMIZE_OFF:
                sendToWindowManager(c->window, aState, c->command == CMD_MAXIMIZE_ON ? 1 : 0, aMaxVert, aMaxHorz, 2);
                break;
            case CMD_CLOSE:
                sendToWindowManager(c->window, aCloseWindow, currentTime.milliseconds, 2, 0, 0);
                break;
        }
    }
}

static void setWanted(Bool on) {
    wanted = on;
    nTracked = 0;
    if (wanted) {
        sendAllIcons = TRUE;
        refresh();
    } else if (timer) {
        TimerCancel(timer);
        scheduled = FALSE;
    }
}

void lorieInitWindows(void) {
    aClientList = atom("_NET_CLIENT_LIST");
    fingerDrag=atom("_XDESX_FINGER_DRAG");
    touchFrame=atom("_XDESX_TOUCH_FRAME");
    touchButtons=atom("_XDESX_TOUCH_BUTTONS");
    aActive = atom("_NET_ACTIVE_WINDOW");
    aName = atom("_NET_WM_NAME");
    aUtf8 = atom("UTF8_STRING");
    aState = atom("_NET_WM_STATE");
    aFullscreen = atom("_NET_WM_STATE_FULLSCREEN");
    aHidden = atom("_NET_WM_STATE_HIDDEN");
    aMaxVert = atom("_NET_WM_STATE_MAXIMIZED_VERT");
    aMaxHorz = atom("_NET_WM_STATE_MAXIMIZED_HORZ");
    aTypeSplash = atom("_NET_WM_WINDOW_TYPE_SPLASH");
    aTypeUtility = atom("_NET_WM_WINDOW_TYPE_UTILITY");
    aTypeToolbar = atom("_NET_WM_WINDOW_TYPE_TOOLBAR");
    aTypeMenu = atom("_NET_WM_WINDOW_TYPE_MENU");
    aSkipTaskbar = atom("_NET_WM_STATE_SKIP_TASKBAR");
    aType = atom("_NET_WM_WINDOW_TYPE");
    aTypeDock = atom("_NET_WM_WINDOW_TYPE_DOCK");
    aTypeDesktop = atom("_NET_WM_WINDOW_TYPE_DESKTOP");
    aIcon = atom("_NET_WM_ICON");
    aPid = atom("_NET_WM_PID");
    aStartupId = atom("_NET_STARTUP_ID");
    aCloseWindow = atom("_NET_CLOSE_WINDOW");
    aGtkFrame = atom("_GTK_FRAME_EXTENTS");
    /* A new server generation starts with no timers and no callbacks */
    timer = lostGrabTimer = NULL;
    scheduled = FALSE;
    nTracked = nWindowPids = 0;
    sendAllIcons = TRUE;
    if (!AddCallback(&PropertyStateCallback, propertyChanged, NULL))
        xlog(ERROR, "Adding PropertyStateCallback failed");
}

/*
 * Requests come on binder and UI threads, but the X server's work queue (QueueWorkProc) is not safe to append to
 * from another thread. So they wait in this list, in order, and lorieDrainWindowsRequests takes them on the server
 * thread: it is called from the callback of the eventfd that lorieWakeServer writes.
 */
static pthread_mutex_t pendingLock = PTHREAD_MUTEX_INITIALIZER;
static Command *pendingHead, *pendingTail;

static void enqueueRequest(Command *c) {
    pthread_mutex_lock(&pendingLock);
    if (pendingTail)
        pendingTail->next = c;
    else
        pendingHead = c;
    pendingTail = c;
    pthread_mutex_unlock(&pendingLock);
    lorieWakeServer();
}

void lorieDrainWindowsRequests(void) {
    Command *c, *next;
    pthread_mutex_lock(&pendingLock);
    c = pendingHead;
    pendingHead = pendingTail = NULL;
    pthread_mutex_unlock(&pendingLock);
    for (; c; c = next) {
        next = c->next;
        if (c->command == CMD_SET_WANTED)
            setWanted(c->window != 0);
        else
            runCommand(c);
        free(c);
    }
}

static void nativeSetWanted(JNIEnv *env, jclass cls, jboolean on) {
    Command *c = calloc(1, sizeof(Command));
    if (!c)
        return;
    c->window = on ? 1 : 0;
    c->command = CMD_SET_WANTED;
    enqueueRequest(c);
}

static void nativeCommand(JNIEnv *env, jclass cls, jint window, jint command) {
    Command *c = calloc(1, sizeof(Command));
    if (!c)
        return;
    c->window = (Window) (uint32_t) window;
    c->command = command;
    enqueueRequest(c);
}

/* From JNI_OnLoad, in the app as well as in the X server; only the X server ever calls them */
void lorieRegisterWindowsNatives(JNIEnv *env) {
    static JNINativeMethod methods[] = {
            {"nativeSetWanted", "(Z)V", (void *) nativeSetWanted},
            {"nativeCommand", "(II)V", (void *) nativeCommand},
    };
    jclass cls = (*env)->FindClass(env, "com/termux/x11/XWindows");
    if (!cls) {
        (*env)->ExceptionClear(env);
        return;
    }
    (*env)->GetJavaVM(env, &vm);
    xwindowsClass = (*env)->NewGlobalRef(env, cls);
    onWindowsMethod = (*env)->GetStaticMethodID(env, cls, "onWindows", "([B)V");
    onIconMethod = (*env)->GetStaticMethodID(env, cls, "onIcon", "(III[I)V");
    if (!onWindowsMethod || !onIconMethod) {
        (*env)->ExceptionClear(env);
        xwindowsClass = NULL;
        return;
    }
    (*env)->RegisterNatives(env, cls, methods, sizeof(methods) / sizeof(methods[0]));
    (*env)->ExceptionClear(env);
}
