/* Non-reparenting WM. Window policy is independent of the output backend. */
#define _POSIX_C_SOURCE 200809L
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
#include "model.h"
#include "layers.h"

static Display *display;
static Window root, check;
static Desktop desk;

#define PROPERTIES(X) \
    X(_NET_SUPPORTED) X(_NET_SUPPORTING_WM_CHECK) X(_NET_WM_NAME) X(_NET_WM_ICON) \
    X(_NET_CLIENT_LIST) X(_NET_CLIENT_LIST_STACKING) X(_NET_ACTIVE_WINDOW) \
    X(_NET_NUMBER_OF_DESKTOPS) X(_NET_CURRENT_DESKTOP) X(_NET_DESKTOP_VIEWPORT) \
    X(_NET_DESKTOP_GEOMETRY) X(_NET_WORKAREA) X(_NET_WM_DESKTOP) \
    X(_NET_WM_WINDOW_TYPE) X(_NET_WM_WINDOW_TYPE_DOCK) X(_NET_WM_WINDOW_TYPE_DESKTOP) \
    X(_NET_WM_STRUT) X(_NET_WM_STRUT_PARTIAL) X(_NET_CLOSE_WINDOW) \
    X(_NET_FRAME_EXTENTS) X(_NET_REQUEST_FRAME_EXTENTS) X(_NET_WM_STATE) \
    X(_NET_WM_STATE_FULLSCREEN) X(_NET_WM_STATE_MAXIMIZED_HORZ) \
    X(_NET_WM_STATE_MAXIMIZED_VERT) X(_NET_WM_STATE_HIDDEN) \
    X(_NET_WM_ALLOWED_ACTIONS) X(_NET_WM_ACTION_CLOSE) X(_NET_WM_ACTION_MINIMIZE) \
    X(_NET_WM_ACTION_MAXIMIZE_HORZ) X(_NET_WM_ACTION_MAXIMIZE_VERT) \
    X(_NET_WM_ACTION_FULLSCREEN) X(_NET_MOVERESIZE_WINDOW) X(_NET_WM_MOVERESIZE) X(_NET_WM_ACTION_MOVE) X(_NET_WM_ACTION_RESIZE) \
    X(_NET_WM_STATE_MODAL) X(_NET_WM_STATE_SKIP_TASKBAR) X(_NET_WM_STATE_ABOVE) \
    X(_NET_WM_STATE_DEMANDS_ATTENTION) X(_NET_WM_USER_TIME) X(_NET_WM_PING) \
    X(_NET_WM_ACTION_ABOVE) X(_NET_SHOWING_DESKTOP) \
    X(_NET_WM_WINDOW_TYPE_NORMAL) X(_NET_WM_WINDOW_TYPE_DIALOG) X(_NET_WM_WINDOW_TYPE_UTILITY) \
    X(_XDESX_TILE_WINDOW) X(UTF8_STRING) X(_MOTIF_WM_HINTS) X(_XDESX_FRAME_FOR) X(_XDESX_TOUCH_FRAME) X(_XDESX_FINGER_DRAG) X(_XDESX_FRAME_STYLE) X(_XDESX_LAYOUT) X(_XDESX_PANEL_SCALE) X(_XDESX_PREFER_DARK) \
    X(_XDESX_TITLEBAR_RULE) X(_XDESX_NATIVE_FULLSCREEN) X(_GTK_FRAME_EXTENTS) X(WM_PROTOCOLS) X(WM_DELETE_WINDOW) \
    X(WM_TAKE_FOCUS) X(WM_STATE) X(WM_CHANGE_STATE) X(_XDESX_RESIZE_PREVIEW) \
    X(_XDESX_SWITCHER) X(_XDESX_CLOSE_PENDING) X(_XDESX_PANEL_REQUEST)
#define INDEX(name) ID##name,
#define NAME(name) #name,
enum { PROPERTIES(INDEX) NUM_ATOMS };
static char *names[] = { PROPERTIES(NAME) };
static Atom atoms[NUM_ATOMS];
#define A(name) atoms[ID##name]
#define EACH(c) for (Client *c = desk.first; c; c = c->next)

static bool claiming, conflict;
static int xerror(Display *d, XErrorEvent *e) {
    if (claiming) conflict = true;
    /* A client can disappear between any event and our next request. */
    if (!claiming && e->error_code != BadWindow && e->error_code != BadMatch &&
        e->error_code != BadDrawable && e->error_code != BadAccess) {
        char msg[128];
        XGetErrorText(d,e->error_code,msg,sizeof(msg));
        fprintf(stderr,"xdesx-wm: request %u on 0x%lx: %s\n", e->request_code,e->resourceid,msg);
    }
    return 0;
}

static void put(Window w, Atom name, Atom type, const unsigned long *values, int n) {
    XChangeProperty(display,w,name,type,32,PropModeReplace,(const unsigned char *)values,n);
}
static void number(Window w, Atom name, unsigned long value) {
    put(w,name,XA_CARDINAL,&value,1);
}
static unsigned long *get(Window w, Atom name, Atom type, unsigned long *n) {
    Atom actual;
    int format;
    unsigned long after;
    unsigned char *data = NULL;
    if (XGetWindowProperty(display,w,name,0,1024,False,type,&actual,&format,n,&after,&data)
        != Success || actual != type || format != 32 || after) {
        if (data) XFree(data);
        *n = 0;
        return NULL;
    }
    return (unsigned long *)data;
}

static unsigned layout_flag(Atom a) {
    if (a == A(_NET_WM_STATE_FULLSCREEN)) return FULL;
    if (a == A(_NET_WM_STATE_MAXIMIZED_HORZ)) return MAX_H;
    if (a == A(_NET_WM_STATE_MAXIMIZED_VERT)) return MAX_V;
    return 0;
}

/* Keep other initial hints, including SKIP_TASKBAR and MODAL, intact. */
static void publish_state(Client *c) {
    Window w = c->key.xid;
    unsigned long n;
    Atom *old = get(w,A(_NET_WM_STATE),XA_ATOM,&n);
    Atom state[1024+8];
    int used = 0;
    for (unsigned long i=0; i<n; i++)
        if (!layout_flag(old[i]) && old[i]!=A(_NET_WM_STATE_HIDDEN) &&
                old[i]!=A(_NET_WM_STATE_MODAL) && old[i]!=A(_NET_WM_STATE_SKIP_TASKBAR) &&
                old[i]!=A(_NET_WM_STATE_ABOVE) && old[i]!=A(_NET_WM_STATE_DEMANDS_ATTENTION)) state[used++]=old[i];
    if (old) XFree(old);
    if (c->layout & FULL) state[used++] = A(_NET_WM_STATE_FULLSCREEN);
    if (c->layout & MAX_H) state[used++] = A(_NET_WM_STATE_MAXIMIZED_HORZ);
    if (c->layout & MAX_V) state[used++] = A(_NET_WM_STATE_MAXIMIZED_VERT);
    if (c->modal) state[used++]=A(_NET_WM_STATE_MODAL);
    if (c->skip_switch) state[used++]=A(_NET_WM_STATE_SKIP_TASKBAR);
    if (c->above) state[used++]=A(_NET_WM_STATE_ABOVE);
    if (c->attention) state[used++]=A(_NET_WM_STATE_DEMANDS_ATTENTION);
    if (c->iconic) state[used++] = A(_NET_WM_STATE_HIDDEN);
    put(w,A(_NET_WM_STATE),XA_ATOM,state,used);
    /* The state names neither a tile nor the size to go back to. Both must outlive
     * this process: its successor only sees the window as it is now. */
    if (c->layout) {
        const unsigned long layout[] = {c->layout,c->normal.x,c->normal.y,c->normal.w,c->normal.h};
        put(w,A(_XDESX_LAYOUT),XA_CARDINAL,layout,5);
    } else XDeleteProperty(display,w,A(_XDESX_LAYOUT));
    unsigned long wm[] = {c->iconic ? IconicState : NormalState, None};
    put(w,A(WM_STATE),A(WM_STATE),wm,2);
}

static void publish_clients(void) {
    Window *list = calloc(desk.count+1,sizeof(Window));
    if (!list) { perror("xdesx-wm: allocating client list"); exit(1); }
    int i=0;
    EACH(c) list[i++] = c->key.xid;
    put(root,A(_NET_CLIENT_LIST),XA_WINDOW,list,i);
    free(list);
}

static bool desktop_window(Window window) {
    Client *c=find(&desk,window);
    return c && c->role==BACKGROUND;
}

/* Read the authoritative X stacking order, including client restacks. Only
 * query on a stack change, never on a stream of window position changes. */
static bool stack_dirty;
static void stack_frame(Client *c);

enum Rank { RANK_BACK, RANK_APP, RANK_ABOVE, RANK_DOCK, RANK_DOCK_CHILD, RANK_FULL, RANKS };
/* A transient follows its owner into the dock or active-fullscreen layer.
 * Bound the walk because clients may supply cyclic transient hints. */
static Client *fullscreen_owner(Client *c) {
    for (size_t n=0;c && n<desk.count;n++,c=resolve(&desk,c->parent))
        if (c->layout & FULL) return c;
    return NULL;
}
static int stack_rank(Client *c, Client *full) {
    if (full && fullscreen_owner(c)==full) return RANK_FULL;
    if (c->role==DOCK) return RANK_DOCK;
    if (c->role==BACKGROUND) return RANK_BACK;
    int rank=RANK_APP;
    for (size_t n=0;c && n<desk.count;n++,c=resolve(&desk,c->parent)) {
        if (c->role==DOCK) return RANK_DOCK_CHILD;
        if (c->above) rank=RANK_ABOVE;
    }
    return rank;
}

/* Insert out-of-order clients below the first higher layer. Native GTK popup
 * windows are override-redirect: leave their stacking relative to the dock
 * intact. ConfigureNotify from these requests never schedules another pass. */
static bool order_docks(Window *children,unsigned n) {
    Window first[RANKS]={0};
    Client *full=fullscreen_owner(desk.active);
    bool changed=false;
    for (unsigned i=0;i<n;i++) {
        Client *c=find(&desk,children[i]);
        if (!c || c->iconic) continue;
        int rank=stack_rank(c,full);
        for (int j=rank+1;j<RANKS;j++) if (first[j]) {
            XWindowChanges v={.sibling=first[j],.stack_mode=Below};
            XConfigureWindow(display,c->key.xid,CWSibling|CWStackMode,&v);
            stack_frame(c);
            changed=true;
            break;
        }
        if (!first[rank]) first[rank]=c->key.xid;
    }
    return changed;
}

static void publish_stack(void) {
    Window parent, r, *children = NULL;
    unsigned int n;
    if (XQueryTree(display,root,&r,&parent,&children,&n)) {
        if (order_docks(children,n)) {
            XFree(children);
            children=NULL;
            if (!XQueryTree(display,root,&r,&parent,&children,&n)) n=0;
        }
        int count = 0;
        for (unsigned int i=0; i<n; i++)
            if (find(&desk,children[i])) children[count++] = children[i];
        put(root,A(_NET_CLIENT_LIST_STACKING),XA_WINDOW,children,count);
        if (children) XFree(children);
    }
    stack_dirty = false;
}

static int inset(unsigned long value, int bound) {
    return value <= (unsigned long)bound ? (int)value : 0;
}
static void read_shadow(Client *c) {
    unsigned long n;
    unsigned long *s = get(c->key.xid,A(_GTK_FRAME_EXTENTS),XA_CARDINAL,&n);
    c->csd = n == 4;
    c->shadow = n == 4 ? (Insets){inset(s[0],4096),inset(s[1],4096),
                                 inset(s[2],4096),inset(s[3],4096)} : (Insets){0};
    if (s) XFree(s);
}

#include "placement.h"
#include "frame.h"

static void place(Client *c) {
    Rect r = geometry(&desk,c);
    XMoveResizeWindow(display,c->key.xid,r.x,r.y,r.w,r.h);
    sync_frame(c,r);
}

#include "interact.h"
#include "resize-cursor.h"

static void refit(Client *c) {
    if (c->role!=APP) return;
    if (c->preferred.w) c->normal=c->preferred;
    Rect before=c->normal;
    fit_client(c,false);
    if (resolve(&desk,drag.target)==c && resizing() && memcmp(&drag.start,&c->normal,sizeof(Rect)))
        end_drag();
    c->preferred=memcmp(&before,&c->normal,sizeof(Rect)) ? before : (Rect){0};
    place(c);
}

static void refresh_frame(Client *c) {
    if (c->role!=APP) return;
    int title=c->title;
    read_frame(c,false);
    if (title!=c->title) {
        if (resolve(&desk,drag.target)==c) end_drag();
        frame_extents(c->key.xid);
        refit(c);
    }
    paint_frame(c);
}

static void update_workarea(void) {
    unsigned long margin[4] = {0};
    int width = desk.screen.w, height = desk.screen.h;
    EACH(c) {
        if (c->role != DOCK || c->iconic) continue;
        unsigned long n;
        unsigned long *s = get(c->key.xid,A(_NET_WM_STRUT_PARTIAL),XA_CARDINAL,&n);
        if (n != 12) {
            if (s) XFree(s);
            s = get(c->key.xid,A(_NET_WM_STRUT),XA_CARDINAL,&n);
        }
        if (n >= 4) for (int i=0; i<4; i++) {
            int amount = inset(s[i],(i<2 ? width : height)-1);
            if ((unsigned long)amount > margin[i]) margin[i] = amount;
        }
        if (s) XFree(s);
    }
    if (margin[0]+margin[1] >= (unsigned long)width) margin[0] = margin[1] = 0;
    if (margin[2]+margin[3] >= (unsigned long)height) margin[2] = margin[3] = 0;
    desk.work = (Rect){(int)margin[0],(int)margin[2],width-(int)(margin[0]+margin[1]),
                       height-(int)(margin[2]+margin[3])};
    unsigned long area[] = {margin[0],margin[2],desk.work.w,desk.work.h};
    put(root,A(_NET_WORKAREA),XA_CARDINAL,area,4);
    unsigned long size[] = {width,height};
    put(root,A(_NET_DESKTOP_GEOMETRY),XA_CARDINAL,size,2);
    EACH(c) refit(c);
}

static void read_hints(Client *c, bool initial) {
    Window w = c->key.xid;
    XWMHints *h = XGetWMHints(display,w);
    c->direct_input = !h || !(h->flags & InputHint) || h->input;
    if (initial && c->role == APP)
        c->iconic = h && (h->flags & StateHint) && h->initial_state == IconicState;
    bool urgent = h && (h->flags & XUrgencyHint);
    if (urgent != c->urgent) c->attention = urgent && c != desk.active;
    c->urgent = urgent;
    if (h) XFree(h);
    XSizeHints size = size_hints(w);
    c->fixed = (size.flags & PMinSize) && (size.flags & PMaxSize) && size.min_width > 0 && size.min_height > 0 &&
        size.min_width == size.max_width && size.min_height == size.max_height;

    int n = 0;
    Atom *list = NULL;
    c->take_focus = c->can_delete = c->can_ping = c->native_full = false;
    if (XGetWMProtocols(display,w,&list,&n)) {
        for (int i=0; i<n; i++) {
            if (list[i] == A(WM_TAKE_FOCUS)) c->take_focus = true;
            if (list[i] == A(WM_DELETE_WINDOW)) c->can_delete = true;
            if (list[i] == A(_NET_WM_PING)) c->can_ping = true;
            if (list[i] == A(_XDESX_NATIVE_FULLSCREEN)) c->native_full = true;
        }
        XFree(list);
    }
    c->no_input = !c->direct_input && !c->take_focus;
    const Atom actions[] = {A(_NET_WM_ACTION_MINIMIZE),A(_NET_WM_ACTION_FULLSCREEN),
        A(_NET_WM_ACTION_MOVE),A(_NET_WM_ACTION_ABOVE),A(_NET_WM_ACTION_CLOSE),
        A(_NET_WM_ACTION_MAXIMIZE_HORZ),A(_NET_WM_ACTION_MAXIMIZE_VERT),A(_NET_WM_ACTION_RESIZE)};
    int count = (int)(sizeof(actions)/sizeof(actions[0])) - (c->fixed ? 3 : 0);
    put(w,A(_NET_WM_ALLOWED_ACTIONS),XA_ATOM,actions,c->role == APP ? count : 0);
}

/* ICCCM WM_TAKE_FOCUS needs a real X server timestamp. The check window
 * belongs to this process, so this round trip never waits on the client. */
static Time server_time(void) {
    XEvent ev;
    number(check,A(WM_TAKE_FOCUS),0);
    XWindowEvent(display,check,PropertyChangeMask,&ev);
    return ev.xproperty.time;
}

static void protocol(Window w, Atom request, Time time) {
    XEvent ev = {0};
    ev.xclient = (XClientMessageEvent){.type=ClientMessage,.window=w,
        .message_type=A(WM_PROTOCOLS),.format=32,.data.l={request,time,request==A(_NET_WM_PING) ? (long)w : 0}};
    XSendEvent(display,w,False,NoEventMask,&ev);
}

/* Click-to-focus must replay the original button to the client. Never put
 * passive grabs on menus or on the panel's windows. */
static void grab_click(Client *c, bool grab) {
    if (!c || c->role != APP) return;
    if (grab && !c->no_input)
        XGrabButton(display,Button1,AnyModifier,c->key.xid,False,ButtonPressMask,
                    GrabModeSync,GrabModeAsync,None,None);
    else XUngrabButton(display,Button1,AnyModifier,c->key.xid);
}

static void set_showing(bool showing) {
    desk.showing=showing;
    number(root,A(_NET_SHOWING_DESKTOP),showing);
}

static void focus(Client *c, Time time) {
    c=modal_target(&desk,c);
    if (c && c->role != APP) return;
    /* Opening a window ends "show desktop". The others stay minimized. A
     * panel popup is part of the desktop. */
    if (c && desk.showing && stack_rank(c,NULL)!=RANK_DOCK_CHILD) {
        EACH(item) item->swept=false;
        set_showing(false);
    }
    if (c && c->iconic) {
        c->iconic=false;
        XMapWindow(display,c->key.xid);
        sync_frame(c,geometry(&desk,c));
        publish_state(c);
    }
    if (c && c->no_input) return;
    if (c && c->attention) {
        c->attention=false;
        publish_state(c);
    }
    if (desk.active != c) {
        end_drag();
        grab_click(desk.active,true);
        grab_click(c,false);
        Client *previous=desk.active;
        set_active(&desk,c);
        paint_frame(previous);
        paint_frame(c);
    }
    Window w = c ? c->key.xid : None;
    if (c) {
        Client *owner=resolve(&desk,c->parent);
        if (owner && !owner->iconic) {
            XRaiseWindow(display,owner->key.xid);
            stack_frame(owner);
        }
        XRaiseWindow(display,w);
        stack_frame(c);
        stack_dirty = true;
        if (c->take_focus && time == CurrentTime) time = server_time();
        /* Globally active clients set their own focus after WM_TAKE_FOCUS.
         * Until then, keystrokes must not go to the previous client. */
        XSetInputFocus(display,c->direct_input ? w : None,RevertToPointerRoot,time);
        if (c->take_focus) protocol(w,A(WM_TAKE_FOCUS),time);
    } else XSetInputFocus(display,PointerRoot,RevertToPointerRoot,time);
    put(root,A(_NET_ACTIVE_WINDOW),XA_WINDOW,&w,1);
}

static void take_thumb(Client *c);
static void drop_thumb(Client *c);

static void iconify(Client *c) {
    if (c->role != APP || c->iconic || c!=modal_target(&desk,c)) return;
    if (switchable(&desk,c)) take_thumb(c);
    c->iconic = true;
    ++c->pending_unmaps;
    XUnmapWindow(display,c->key.xid);
    sync_frame(c,geometry(&desk,c));
    publish_state(c);
    if (desk.active == c) focus(next_focus(&desk,c),CurrentTime);
}

/* Minimize every application window, then bring back exactly those. */
static void show_desktop(bool show) {
    if (show==desk.showing) return;
    if (show) {
        focus(NULL,CurrentTime);
        /* iconify refuses the owner of a visible modal child. */
        for (bool again=true;again;) {
            again=false;
            EACH(c) {
                if (c->role!=APP || c->iconic || stack_rank(c,NULL)==RANK_DOCK_CHILD) continue;
                iconify(c);
                if (c->iconic) c->swept=again=true;
            }
        }
        set_showing(true);
        return;
    }
    set_showing(false);
    Client *top=NULL;
    EACH(c) {
        if (!c->swept) continue;
        c->swept=c->iconic=false;
        XMapWindow(display,c->key.xid);
        sync_frame(c,geometry(&desk,c));
        publish_state(c);
        if (focusable(c) && (!top || c->last_focus>top->last_focus)) top=c;
    }
    if (top) focus(top,CurrentTime);
}

#include "switcher.h"

static void forget(Client *c, bool destroyed) {
    if (c->role == APP) end_cycle(true);
    if (resolve(&desk,drag.target) == c) end_drag();
    bool dock = c->role == DOCK;
    bool refocus = desk.active == c;
    Client *next = refocus ? next_focus(&desk,c) : NULL;
    if (!destroyed) {
        Window w = c->key.xid;
        grab_click(c,false);
        XSelectInput(display,w,NoEventMask);
        XDeleteProperty(display,w,A(WM_STATE));
        XDeleteProperty(display,w,A(_NET_WM_ALLOWED_ACTIONS));
        XDeleteProperty(display,w,A(_NET_FRAME_EXTENTS));
        XDeleteProperty(display,w,A(_NET_WM_DESKTOP));
        XDeleteProperty(display,w,A(_XDESX_LAYOUT));
    }
    if (!destroyed) clear_frame_style(c);
    destroy_frame(c);
    drop_thumb(c);
    detach(&desk,c);
    if (refocus) focus(next,CurrentTime);
    if (dock) update_workarea();
    publish_clients();
    stack_dirty = true;
}

static void read_parent(Client *c) {
    Window owner = None;
    XGetTransientForHint(display,c->key.xid,&owner);
    Client *p = find(&desk,owner);
    c->parent = p && p != c ? p->key : (WindowKey){0};
}

/* Toolkits leave a window without a wanted position at the origin. Open it
 * centered, and step aside from windows already standing on that spot. */
static void place_new(Client *c, bool restored) {
    Rect *r=&c->normal, work=available(c);
    if (c->role!=APP || resolve(&desk,c->parent)) return;
    if (!restored) {
        XSizeHints hints=size_hints(c->key.xid);
        if (hints.flags & USPosition) return;
        r->x=work.x+(work.w-r->w)/2;
        r->y=work.y+(work.h-r->h)/2;
        keep_reachable(r,work,true);
    }
    int step=(32*panel_scale+50)/100;
    for (size_t n=0;n<desk.count;n++) {
        bool taken=false;
        EACH(o)
            if (o!=c && o->role==APP && !o->iconic && !o->layout &&
                    o->normal.x==r->x && o->normal.y==r->y) taken=true;
        if (!taken || r->x+step+r->w>work.x+work.w || r->y+step+r->h>work.y+work.h) break;
        r->x+=step;
        r->y+=step;
    }
}

/* An application that was slow to open: the window in use has had a key or a
 * click since the launch. Toolkits put both times in _NET_WM_USER_TIME, for a
 * new window from its startup ID. The application in use may always open more.
 * ponytail: the limit is for a child that inherited an old startup ID. */
static bool overtaken(Window w, Client *user) {
    unsigned long opened=cardinal(w,A(_NET_WM_USER_TIME),0), used=cardinal(user->key.xid,A(_NET_WM_USER_TIME),0);
    int32_t late=(int32_t)((uint32_t)used-(uint32_t)opened);
    if (!opened || !used || late<500 || late>60000) return false;
    XClassHint a={0}, b={0};
    XGetClassHint(display,w,&a);
    XGetClassHint(display,user->key.xid,&b);
    bool same=a.res_class && b.res_class && !strcmp(a.res_class,b.res_class);
    if (a.res_name) XFree(a.res_name);
    if (a.res_class) XFree(a.res_class);
    if (b.res_name) XFree(b.res_name);
    if (b.res_class) XFree(b.res_class);
    return !same;
}

/* What publish_state() of the manager before this one left. An axis that is not
 * taken up by the layout can have moved since, so the window itself is right. */
static void read_layout(Client *c) {
    unsigned long n;
    unsigned long *old = get(c->key.xid,A(_XDESX_LAYOUT),XA_CARDINAL,&n);
    if (n == 5 && old[0]<=(FULL|MAX_H|MAX_V|TILED) && (int)old[3]>0 && (int)old[3]<=65535 &&
            (int)old[4]>0 && (int)old[4]<=65535) {
        c->layout |= old[0] & TILED;
        if (c->layout & (MAX_H|FULL|TILED)) { c->normal.x=(int)old[1]; c->normal.w=(int)old[3]; }
        if (c->layout & (MAX_V|FULL|TILED)) { c->normal.y=(int)old[2]; c->normal.h=(int)old[4]; }
    }
    if (old) XFree(old);
}

static void manage(Window w, bool existing) {
    if (w == check) return;
    Client *c = find(&desk,w);
    if (c) {
        XMapWindow(display,w);
        focus(c,CurrentTime);
        return;
    }
    XWindowAttributes attr;
    if (!XGetWindowAttributes(display,w,&attr)) return;
    if (attr.override_redirect || attr.class == InputOnly) {
        if (!existing) XMapWindow(display,w);
        return;
    }
    unsigned long count;
    bool minimized = false;
    if (existing && attr.map_state != IsViewable) {
        /* Left minimized by the manager before this one. */
        unsigned long *old = get(w,A(WM_STATE),A(WM_STATE),&count);
        minimized = old && count && old[0] == IconicState;
        if (old) XFree(old);
        if (!minimized) return;
    }

    Atom *types = get(w,A(_NET_WM_WINDOW_TYPE),XA_ATOM,&count);
    enum Role role = APP;
    if (count && types[0]==A(_NET_WM_WINDOW_TYPE_DOCK)) role = DOCK;
    if (count && types[0]==A(_NET_WM_WINDOW_TYPE_DESKTOP)) role = BACKGROUND;
    if (types) XFree(types);
    c = attach(&desk,w,(Rect){attr.x,attr.y,attr.width,attr.height},role);
    if (!c) { perror("xdesx-wm: attaching client"); exit(1); }
    XSelectInput(display,w,PropertyChangeMask);
    read_parent(c);
    read_shadow(c);
    Atom *state = get(w,A(_NET_WM_STATE),XA_ATOM,&count);
    if (role == APP) for (unsigned long i=0; i<count; i++) {
        c->layout |= layout_flag(state[i]);
        if (state[i]==A(_NET_WM_STATE_MODAL)) c->modal=true;
        if (state[i]==A(_NET_WM_STATE_SKIP_TASKBAR)) c->skip_switch=true;
        if (state[i]==A(_NET_WM_STATE_ABOVE)) c->above=true;
        if (state[i]==A(_NET_WM_STATE_DEMANDS_ATTENTION)) c->attention=true;
    }
    if (state) XFree(state);
    if (existing && role == APP) read_layout(c);
    read_hints(c,!existing);
    if (c->fixed && !existing) c->layout &= FULL;
    if (minimized && role == APP) c->iconic = true;
    Rect asked=c->normal;
    if (role==APP) read_frame(c,!existing);
    bool restored=memcmp(&asked,&c->normal,sizeof(Rect))!=0;
    XSetWindowBorderWidth(display,w,0);
    frame_extents(w);
    number(w,A(_NET_WM_DESKTOP),0);
    if (role==APP) {
        fit_client(c,!existing);
        if (!existing && (restored || (!asked.x && !asked.y))) place_new(c,restored);
        place(c);
    }
    XDeleteProperty(display,w,A(_XDESX_CLOSE_PENDING));
    /* A user time of zero asks not to take the focus. Open such a window
     * behind the one in use and mark it. A modal dialog of that one still
     * has to take over. */
    Client *user=desk.active;
    bool quiet=!existing && role==APP && !c->iconic && user && modal_target(&desk,user)==user &&
               (!cardinal(w,A(_NET_WM_USER_TIME),1) || overtaken(w,user));
    if (quiet && !c->skip_switch && resolve(&desk,c->parent)!=user) {
        c->attention=true;
        XConfigureWindow(display,w,CWSibling|CWStackMode,
                         &(XWindowChanges){.sibling=user->key.xid,.stack_mode=Below});
        stack_frame(c);
    }
    publish_state(c);
    if (!c->iconic && !existing) XMapWindow(display,w);
    if (role == DOCK) update_workarea();
    if (role == BACKGROUND) XLowerWindow(display,w);
    if (existing || c->iconic || quiet) grab_click(c,true);
    else if (role == APP) focus(c,CurrentTime);
    if (cycle.active) paint_switcher();
    publish_clients();
    stack_dirty = true;
}

/* Maximized axes and fullscreen are WM-owned. A denied ConfigureRequest
 * still needs a ConfigureNotify so a toolkit waiting on it can continue. */
static void configure(Client *c, unsigned mask, XWindowChanges v) {
    Window w = c->key.xid;
    Rect before=c->normal;
    if (mask & (CWX|CWY|CWWidth|CWHeight) && !c->layout) c->preferred=(Rect){0};
    if (!(c->layout & (MAX_H|FULL|TILED))) {
        if (mask & CWX) c->normal.x = v.x;
        if ((mask & CWWidth) && v.width>0) c->normal.w = v.width;
    }
    if (!(c->layout & (MAX_V|FULL|TILED))) {
        if (mask & CWY) c->normal.y = v.y;
        if ((mask & CWHeight) && v.height>0) c->normal.h = v.height;
    }
    Rect requested=c->normal;
    if (c->role==APP && !c->layout) {
        Rect work=available(c);
        /* Asking again for the size it has must not undo a move. */
        bool sized=c->normal.w!=before.w || c->normal.h!=before.h;
        if (sized && (c->normal.w>work.w || c->normal.h>work.h))
            fit_client(c,false);
        else if (mask & (CWX|CWY)) keep_moved(&c->normal,work);
    }
    bool adjusted=memcmp(&requested,&c->normal,sizeof(Rect))!=0;
    /* A real application-initiated geometry change supersedes a pending
     * outline. Restacking or a request for the current size can keep it. */
    if (resolve(&desk,drag.target)==c && resizing() && memcmp(&drag.start,&c->normal,sizeof(Rect)))
        end_drag();
    if (adjusted) mask|=CWX|CWY|CWWidth|CWHeight;
    Rect r = geometry(&desk,c);
    v.x = r.x; v.y = r.y; v.width = r.w; v.height = r.h;
    v.border_width = 0;
    XConfigureWindow(display,w,mask,&v);
    if (c->role==APP) sync_frame(c,r);
    if (mask & CWStackMode) {
        stack_frame(c);
        stack_dirty = true;
    }
    if (adjusted || c->layout || (mask & CWBorderWidth)) {
        XEvent ev = {0};
        ev.xconfigure = (XConfigureEvent){.type=ConfigureNotify,.event=w,.window=w,
            .x=r.x,.y=r.y,.width=r.w,.height=r.h};
        XSendEvent(display,w,False,StructureNotifyMask,&ev);
    }
}

#include "actions.h"

static void request(XClientMessageEvent *m) {
    if (m->format != 32) return;
    if (m->message_type == A(_NET_REQUEST_FRAME_EXTENTS)) {
        frame_extents(m->window);
        return;
    }
    long *data = m->data.l;
    if (m->message_type==A(_XDESX_FINGER_DRAG)) {
        /* Direct touch owns its stream, including cancel. No X grabs or
         * synthetic clicks on applications under an off-screen grip. */
        int part,op=data[0],x=data[1],y=data[2];
        uint32_t serial=(uint32_t)data[3];
        Client *c=frame_owner(m->window,&part);
        if (!serial || !c || part || !c->frame_mapped || !focusable(c) || op<0 ||
                x<0 || y<0 || x>65535 || y>65535) return;
        if (op<=MOVE) {
            if (drag.finger) cancel_drag();
            if (drag.target.xid || (c->layout & FULL) || (op<MOVE && (c->layout || c->fixed))) return;
            focus(c,CurrentTime);
            if (desk.active!=c) return;
            drag_origin(c,op,x,y,0);
            drag.finger=serial;
            drag.hints=size_hints(c->key.xid);
        } else if (serial==drag.finger && c==resolve(&desk,drag.target)) {
            if (op==9) drag_pointer(c,x,y,false);
            if (op==10) {
                if (drag.direction==MOVE) drag_pointer(c,x,y,true);
                release_drag(&(XButtonEvent){.x_root=x,.y_root=y});
            }
            if (op==11) cancel_drag();
        }
        return;
    }
    if (m->message_type == A(_NET_SHOWING_DESKTOP)) {
        show_desktop(data[0]!=0);
        return;
    }
    if (m->message_type == A(WM_PROTOCOLS)) {
        /* The answer to a ping comes back to the root window. */
        if (m->window==root && data[0]==(long)A(_NET_WM_PING) && find(&desk,data[2]) &&
                (uint32_t)cardinal(data[2],A(_XDESX_CLOSE_PENDING),0)==(uint32_t)data[1])
            XDeleteProperty(display,data[2],A(_XDESX_CLOSE_PENDING));
        return;
    }
    Client *c = find(&desk,m->window);
    if (!c || c->role != APP) return;
    if (m->message_type == A(_NET_ACTIVE_WINDOW)) {
        focus(c,CurrentTime);
    } else if (m->message_type == A(_XDESX_TILE_WINDOW)) {
        static const unsigned tiles[]={0,TILE_LEFT,TILE_RIGHT,TILE_LEFT|TILE_TOP,TILE_RIGHT|TILE_TOP,
                                       TILE_LEFT|TILE_BOTTOM,TILE_RIGHT|TILE_BOTTOM};
        if (data[0]<0 || data[0]>6 || c->dialog || (c->layout & FULL)) return;
        focus(c,CurrentTime);
        if (desk.active==c)
            set_layout(c,tiles[data[0]]);
    } else if (m->message_type == A(WM_CHANGE_STATE) && data[0] == IconicState) {
        iconify(c);
    } else if (m->message_type == A(_NET_CLOSE_WINDOW)) {
        ask_close(c,data[0]);
    } else if (m->message_type == A(_NET_WM_STATE)) {
        unsigned mask = layout_flag(data[1]) | layout_flag(data[2]);
        if (data[0]<0 || data[0]>2) return;
        bool modal=data[1]==(long)A(_NET_WM_STATE_MODAL) || data[2]==(long)A(_NET_WM_STATE_MODAL);
        bool skip=data[1]==(long)A(_NET_WM_STATE_SKIP_TASKBAR) || data[2]==(long)A(_NET_WM_STATE_SKIP_TASKBAR);
        bool above=data[1]==(long)A(_NET_WM_STATE_ABOVE) || data[2]==(long)A(_NET_WM_STATE_ABOVE);
        if (above) {
            c->above=data[0]==2 ? !c->above : data[0]==1;
            stack_dirty=true;
        }
        bool attention=data[1]==(long)A(_NET_WM_STATE_DEMANDS_ATTENTION) ||
                       data[2]==(long)A(_NET_WM_STATE_DEMANDS_ATTENTION);
        if (attention) c->attention=c!=desk.active && (data[0]==2 ? !c->attention : data[0]==1);
        if (modal) c->modal=data[0]==2 ? !c->modal : data[0]==1;
        if (skip) c->skip_switch=data[0]==2 ? !c->skip_switch : data[0]==1;
        unsigned before=c->layout;
        change_layout(c,data[0],mask);
        if (c->fixed) c->layout &= before|FULL;
        if (before!=c->layout) layout_changed(c,before);
        else if (modal || skip || above || attention) publish_state(c);
        if (modal && c->modal && resolve(&desk,c->parent)==desk.active && !c->iconic) focus(c,CurrentTime);
    } else if (m->message_type == A(_NET_WM_MOVERESIZE)) {
        begin_drag(c,data[2],(int)data[0],(int)data[1],(unsigned)data[3]);
    } else if (m->message_type == A(_NET_MOVERESIZE_WINDOW)) {
        unsigned mask = ((unsigned long)data[0] >> 8) & 15;
        if (mask) configure(c,mask,(XWindowChanges){
            .x=(int)data[1],.y=(int)data[2],.width=(int)data[3],.height=(int)data[4]});
    }
}

static void dispatch(XEvent *e) {
    Client *c;
    switch (e->type) {
    case Expose:
        if (!e->xexpose.count) paint_frame(frame_owner(e->xexpose.window,NULL));
        break;
    case MappingNotify:
        XRefreshKeyboardMapping(&e->xmapping);
        if (e->xmapping.request!=MappingPointer) grab_shortcuts();
        break;
    case MapRequest:
        manage(e->xmaprequest.window,false);
        break;
    case ConfigureRequest: {
        XConfigureRequestEvent *q = &e->xconfigurerequest;
        XWindowChanges v = {q->x,q->y,q->width,q->height,q->border_width,q->above,q->detail};
        c = find(&desk,q->window);
        if (c) configure(c,q->value_mask,v);
        else XConfigureWindow(display,q->window,q->value_mask,&v);
        break;
    }
    case ConfigureNotify:
        if (e->xconfigure.window == root && !e->xconfigure.send_event) {
            end_drag();
            end_cycle(true);
            desk.screen = (Rect){0,0,e->xconfigure.width,e->xconfigure.height};
            update_workarea();
        }
        break;
    case UnmapNotify:
        c = find(&desk,e->xunmap.window);
        if (c && c->pending_unmaps && !e->xunmap.send_event) c->pending_unmaps--;
        else if (c) forget(c,false);
        break;
    case DestroyNotify:
        c = find(&desk,e->xdestroywindow.window);
        if (c) forget(c,true);
        break;
    case ReparentNotify:
        c = find(&desk,e->xreparent.window);
        if (c && e->xreparent.parent != root) forget(c,false);
        break;
    case KeyPress:
    case KeyRelease:
        if (!e->xkey.send_event) {
            if (drag.target.xid) {
                if (e->type==KeyPress) drag_key(&e->xkey);
            } else shortcut(&e->xkey);
        }
        break;
    case EnterNotify:
        frame_hover(e->xcrossing.window,e->xcrossing.y,e->xcrossing.x_root,e->xcrossing.y_root);
        break;
    case MotionNotify:
        /* An arrow click opens the menu. A drag from the same spot still moves the title. */
        if(control.key.xid && control.action==MENU_BUTTON && (e->xmotion.state&Button1Mask) &&
                (abs(e->xmotion.x_root-control.x)>4 || abs(e->xmotion.y_root-control.y)>4)){
            Client *owner=resolve(&desk,control.key);
            control.key=(WindowKey){0};
            if(owner && owner==desk.active && owner->frame[0]==e->xmotion.window)
                begin_drag(owner,MOVE,control.x,control.y,Button1);
        }
        c = resolve(&desk,drag.target);
        if (c && !drag.finger && drag.direction < KEY_SIZE) {
            /* Coalesce only adjacent motion. Never consume a release, a
             * keyboard adjustment or a client request out of order. */
            while (XEventsQueued(display,QueuedAlready)) {
                XEvent next;
                XPeekEvent(display,&next);
                if (next.type!=MotionNotify || next.xmotion.window!=e->xmotion.window) break;
                XNextEvent(display,e);
            }
            drag_pointer(c,e->xmotion.x_root,e->xmotion.y_root,false);
        } else if (!c) frame_hover(e->xmotion.window,e->xmotion.y,e->xmotion.x_root,e->xmotion.y_root);
        break;
    case ButtonRelease:
        // Open only on a real release over bare wallpaper, after the implicit grab.
        if (!e->xbutton.send_event && e->xbutton.window==root && e->xbutton.subwindow==None &&
                e->xbutton.button==Button3 && !drag.target.xid && !(e->xbutton.state & alt_mask)) {
            ask_panel(ASK_DESKTOP,None,e->xbutton.x_root,e->xbutton.y_root);
            break;
        }
        if (!drag.finger && drag.target.xid && (!drag.button || drag.button==e->xbutton.button))
            release_drag(&e->xbutton);
        else release_control(&e->xbutton);
        break;
    case ButtonPress:
        if (drag.finger) cancel_drag();
        if (drag.target.xid) {
            if (drag.direction>=KEY_SIZE) commit_drag();
            else end_drag();
            break;
        }
        if (e->xbutton.send_event || press_alt(&e->xbutton) || press_switcher(&e->xbutton) || press_frame(&e->xbutton)) break;
        if (e->xbutton.window == root) {
            /* The wallpaper is the root pixmap. Give panel popups the same
             * FocusOut as an app click, but ignore presses from children. */
            c = desk.active;
            if (e->xbutton.subwindow == None && e->xbutton.button == Button1 &&
                c && c->skip_switch && !c->modal) {
                Client *owner = resolve(&desk,c->parent);
                if (owner && owner->role == DOCK) focus(next_focus(&desk,c),e->xbutton.time);
            }
            break;
        }
        c = find(&desk,e->xbutton.window);
        if (focusable(c)) {
            focus(c,e->xbutton.time);
            if (c!=desk.active) {
                XAllowEvents(display,AsyncPointer,e->xbutton.time);
                break;
            }
        }
        XAllowEvents(display,ReplayPointer,e->xbutton.time);
        break;
    case ClientMessage:
        request(&e->xclient);
        break;
    case PropertyNotify: {
        Atom a = e->xproperty.atom;
        if (e->xproperty.window==root && (a==A(_XDESX_PANEL_SCALE) || a==A(_XDESX_PREFER_DARK))) {
            int before=panel_scale;
            bool old_dark=dark;
            read_style();
            if (before!=panel_scale) update_resize_cursors();
            if (before!=panel_scale || old_dark!=dark) EACH(item) refresh_frame(item);
            break;
        }
        c = find(&desk,e->xproperty.window);
        if (!c) break;
        if (a == XA_WM_TRANSIENT_FOR) { read_parent(c); stack_dirty=true; }
        if (a==A(_NET_WM_ICON)) {
            drop_frame_icon(c);
            paint_frame(c);
        }
        if (a==XA_WM_NAME || a==A(_NET_WM_NAME)) paint_frame(c);
        if (a == XA_WM_HINTS || a == XA_WM_NORMAL_HINTS || a == A(WM_PROTOCOLS)) {
            bool direct = c->direct_input, take = c->take_focus, no_input = c->no_input;
            bool attention = c->attention, fixed = c->fixed;
            read_hints(c,false);
            if (attention != c->attention) publish_state(c);
            if (fixed != c->fixed) paint_frame(c);
            if (desk.active == c && (direct != c->direct_input || take != c->take_focus))
                focus(c->no_input ? next_focus(&desk,c) : c,CurrentTime);
            else if (desk.active != c && no_input != c->no_input) grab_click(c,true);
        }
        if (a == A(_GTK_FRAME_EXTENTS)) {
            read_shadow(c);
            if (c->layout & FULL) place(c);
        }
        if (a==A(_GTK_FRAME_EXTENTS) || a==A(_MOTIF_WM_HINTS) || a==A(_XDESX_TITLEBAR_RULE) ||
                a==XA_WM_CLASS || a==XA_WM_TRANSIENT_FOR || a==A(_NET_WM_WINDOW_TYPE) ||
                a==XA_WM_HINTS || a==A(WM_PROTOCOLS)) refresh_frame(c);
        if (c->role == DOCK && (a==A(_NET_WM_STRUT) || a==A(_NET_WM_STRUT_PARTIAL)))
            update_workarea();
        break;
    }
    }
}

static bool start(void) {
    root = DefaultRootWindow(display);
    XSetErrorHandler(xerror);
    claiming = true;
    const long root_events = SubstructureRedirectMask | SubstructureNotifyMask |
                             StructureNotifyMask | PropertyChangeMask;
    XSelectInput(display,root,root_events);
    XSync(display,False);
    claiming = false;
    if (conflict) {
        fputs("xdesx-wm: cannot claim root, another WM may be running\n",stderr);
        return false;
    }
    /* ButtonPressMask is exclusive. A separate desktop client owning it
     * must not prevent the WM from acquiring SubstructureRedirectMask. */
    XSelectInput(display,root,root_events | ButtonPressMask | ButtonReleaseMask);

    XInternAtoms(display,names,NUM_ATOMS,False,atoms);
    int event,error;
    has_shape=XShapeQueryExtension(display,&event,&error);
    read_style();
    update_resize_cursors();
    grab_shortcuts();
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC,&now);
    desk.session = (uint64_t)now.tv_sec*1000000000 + now.tv_nsec;
    desk.screen = (Rect){0,0,DisplayWidth(display,DefaultScreen(display)),
                              DisplayHeight(display,DefaultScreen(display))};
    check = XCreateSimpleWindow(display,root,-1,-1,1,1,0,0,0);
    put(check,A(_NET_SUPPORTING_WM_CHECK),XA_WINDOW,&check,1);
    const unsigned char title[] = "xdesx-wm";
    XChangeProperty(display,check,A(_NET_WM_NAME),A(UTF8_STRING),8,PropModeReplace,title,sizeof(title)-1);
    XSelectInput(display,check,PropertyChangeMask);
    put(root,A(_NET_SUPPORTED),XA_ATOM,atoms,IDUTF8_STRING);
    number(root,A(_NET_NUMBER_OF_DESKTOPS),1);
    number(root,A(_NET_CURRENT_DESKTOP),0);
    set_showing(false);
    const unsigned long viewport[2] = {0,0};
    put(root,A(_NET_DESKTOP_VIEWPORT),XA_CARDINAL,viewport,2);
    update_workarea();

    Window r, parent, *children = NULL;
    unsigned int n;
    if (!XQueryTree(display,root,&r,&parent,&children,&n)) return false;
    for (unsigned int i=0; i<n; i++) manage(children[i],true);
    if (children) XFree(children);
    Client *top = NULL;
    EACH(c) {
        read_parent(c); /* existing children can precede their owner */
        if (focusable(c)) top = c;
    }
    focus(top,CurrentTime);
    publish_clients();
    publish_stack();
    XSync(display,False);
    return true;
}

#ifdef __ANDROID__
int probe_ahb(Display *d);
int probe_surface(Display *d);
#endif

/* A manager stuck in one event leaves the desktop without frames or focus
 * while its process lives on, so nobody restarts it. Time only the work: an
 * idle desktop has no timer and never wakes for this. The second alarm ends
 * it, not the first: a process Android froze for a while gets its alarm on
 * waking and must have the chance to go on. */
#ifndef HANG_SECONDS
#define HANG_SECONDS 5
#endif
static volatile sig_atomic_t hung;
static void hang(int signal) {
    (void)signal;
    if (hung++) {
        static const char text[] = "xdesx-wm: stuck in one event, ending\n";
        ssize_t n = write(STDERR_FILENO,text,sizeof(text)-1);
        (void)n;
        _exit(1);
    }
    alarm(HANG_SECONDS);
}

int main(int argc, char **argv) {
#ifdef __ANDROID__
    /* Keep a diagnostic failure isolated from the session's owning WM. */
    bool surface = argc == 2 && !strcmp(argv[1],"--probe-surface");
    if (surface || (argc == 2 && !strcmp(argv[1],"--probe-ahb"))) {
        /* Bound XOpenDisplay and synchronous X replies as well as socket I/O. */
        signal(SIGPIPE,SIG_IGN);
        alarm(20);
        Display *probe = XOpenDisplay(NULL);
        if (!probe) return 1;
        int status = probe_ahb(probe);
        if (!status && surface) status = probe_surface(probe);
        XCloseDisplay(probe);
        alarm(0);
        return status;
    }
#endif
    bool preview = argc > 1 && !strcmp(argv[1],"--layers");
    if (preview) { --argc; ++argv; }
    int ready_fd = -1;
    if (argc == 3 && !strcmp(argv[1],"--ready-fd")) {
        char *end;
        long fd = strtol(argv[2],&end,10);
        if (*end || fd < 3 || fd > INT_MAX) return 2;
        ready_fd = (int)fd;
    } else if (argc != 1) return 2;

#ifdef __ANDROID__
    char sdk[PROP_VALUE_MAX]={0},soc[PROP_VALUE_MAX]={0};
    __system_property_get("ro.build.version.sdk",sdk);
    __system_property_get("ro.soc.model",soc);
    fprintf(stderr,"xdesx-wm: starting pid=%ld sdk=%s soc=%s\n",(long)getpid(),sdk,soc);
#endif
    sigaction(SIGALRM,&(struct sigaction){.sa_handler=hang,.sa_flags=SA_RESTART},NULL);
    alarm(HANG_SECONDS);
    display = XOpenDisplay(NULL);
    if (!display) {
        fputs("xdesx-wm: cannot open display\n",stderr);
        return 1;
    }
    smooth_frames=preview;
    if (!start()) {
        fputs("xdesx-wm: failed to take over desktop\n",stderr);
        XCloseDisplay(display);
        return 1;
    }
    Layers *layers = preview ? layers_start(display,check,desktop_window) : NULL;
    if (preview && !layers) {
        fputs("xdesx-wm: cannot start isolated window layers\n",stderr);
        XCloseDisplay(display);
        return 1;
    }
    /* Publish ownership only after the compositor, if requested, also started.
     * The panel uses this property to retire its recovery UI. */
    put(root,A(_NET_SUPPORTING_WM_CHECK),XA_WINDOW,&check,1);
    XSync(display,False);
    fprintf(stderr,"xdesx-wm: ready pid=%ld clients=%zu screen=%dx%d compositor=%d\n",
            (long)getpid(),desk.count,desk.screen.w,desk.screen.h,preview);
    if (ready_fd >= 0) {
        ssize_t n;
        do n = write(ready_fd,"ready\n",6); while (n < 0 && errno == EINTR);
        close(ready_fd);
        if (n != 6) return 1;
    }
    unsigned burst = 0;
    for (;;) {
        XEvent event;
        if (layers) layers_wait(layers);
        if (!XPending(display)) {
            alarm(0);
            XPeekEvent(display,&event);
        }
        hung = 0;
        alarm(HANG_SECONDS);
        XNextEvent(display,&event);
        dispatch(&event);
        if (stack_dirty) publish_stack();
        if (layers) {
            layers = layers_event(layers,&event);
            if (!layers) {
                smooth_frames=false;
                /* An explicit input shape would retain its previous size
                 * when a title grows after compositor handoff. */
                EACH(item) if (item->frame[0]) {
                    XShapeCombineMask(display,item->frame[0],ShapeInput,0,0,None,ShapeSet);
                    XDeleteProperty(display,item->frame[0],A(_XDESX_FRAME_STYLE));
                    if (item->frame_mapped) {
                        round_title(item);
                        paint_frame(item);
                    }
                }
                continue;
            }
            /* Batch queued events but keep presenting during continuous input. */
            if (++burst >= 64 || !XPending(display)) {
                layers_present(layers);
                burst = 0;
            }
        }
    }
}
