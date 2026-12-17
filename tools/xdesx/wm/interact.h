/* Included by main.c after the X11 and geometry helpers. Interactive
 * placement belongs to one generation of a client and ends with its grabs. */
#include "outline.h"
enum { MOVE = 8, KEY_SIZE, KEY_MOVE, CANCEL };
static struct {
    WindowKey target;
    Rect start, original, preferred, pending;
    OutlineEdge edges[4];
    int line;
    unsigned layout;
    bool moved;
    int direction, x, y, last_x, last_y;
    unsigned button;
    XSizeHints hints;
} drag;

/* Focus, layout and output changes can interrupt a resize. Only an explicit
 * acceptance should commit the outline to the application. */
static void end_drag(void) {
    if (!drag.target.xid) return;
    for (int i=0;i<4;i++)
        if (drag.edges[i].window) XDestroyWindow(display,drag.edges[i].window);
    XUngrabPointer(display,CurrentTime);
    XUngrabKeyboard(display,CurrentTime);
    memset(&drag,0,sizeof(drag));
}

static bool resizing(void) {
    return drag.direction<MOVE || drag.direction==KEY_SIZE;
}

static void commit_drag(void) {
    Client *c=resolve(&desk,drag.target);
    if (c && resizing() && drag.moved && memcmp(&drag.pending,&c->normal,sizeof(Rect))) {
        c->preferred=(Rect){0};
        c->normal=drag.pending;
        place(c);
    }
    end_drag();
}

static void cancel_drag(void) {
    Client *c = resolve(&desk,drag.target);
    if (c && !resizing() && drag.moved) {
        c->normal=drag.original;
        c->preferred=drag.preferred;
        c->layout=drag.layout;
        place(c);
        publish_state(c);
    }
    end_drag();
}

static void begin_drag(Client *c, long direction, int x, int y, unsigned button) {
    if (direction == CANCEL) {
        if (resolve(&desk,drag.target) == c) cancel_drag();
        return;
    }
    if (direction < 0 || direction > KEY_MOVE || drag.target.xid || (c->layout && (direction!=MOVE || (c->layout & FULL))) ||
        !focusable(c) || c != desk.active) return;
    if (XGrabKeyboard(display,root,False,GrabModeAsync,GrabModeAsync,CurrentTime) != GrabSuccess)
        return;
    if (XGrabPointer(display,root,False,ButtonReleaseMask|ButtonPressMask|PointerMotionMask,
            GrabModeAsync,GrabModeAsync,None,direction<MOVE?resize_cursor[direction]:None,CurrentTime) != GrabSuccess) {
        XUngrabKeyboard(display,CurrentTime);
        return;
    }
    drag.target = c->key;
    drag.start=drag.original=drag.pending=c->normal;
    drag.line=(panel_scale*3+50)/100;
    drag.layout=c->layout;
    drag.preferred=c->preferred;
    drag.moved=false;
    drag.direction = (int)direction;
    drag.button = button;
    drag.x=drag.last_x=x;
    drag.y=drag.last_y=y;
    if (direction < KEY_SIZE && button >= 1 && button <= 5) {
        /* The client releases its grab before requesting ours. A fast click
         * can have ended in this gap, leaving no ButtonRelease for the WM. */
        Window r, child;
        int rx, ry, wx, wy;
        unsigned mask;
        if (!XQueryPointer(display,root,&r,&child,&rx,&ry,&wx,&wy,&mask) ||
            !(mask & (Button1Mask << (button-1)))) {
            end_drag();
            return;
        }
    }
    drag.hints=size_hints(c->key.xid);
}

static void drag_by(Client *c, Rect r, int dx, int dy, bool final) {
    int dir = drag.direction;
    if (!drag.moved && !dx && !dy) return;
    if (c->layout) {
        Rect old=geometry(&desk,c);
        if (dx>-4 && dx<4 && dy>-4 && dy<4) return;
        c->layout=0;
        r.x=drag.x-(int)((int64_t)(drag.x-old.x)*r.w/old.w);
        r.y=old.y;
        drag.start=r;
        publish_state(c);
    }
    drag.moved=true;
    if (dir == MOVE || dir == KEY_MOVE) {
        c->preferred=(Rect){0};
        r.x += dx;
        r.y += dy;
    } else {
        /* EWMH directions go clockwise from the top left. */
        bool left = dir == 0 || dir >= 6;
        bool top = dir <= 2;
        if (dir == KEY_SIZE) left = false;
        int dw = (dir == 1 || dir == 5) ? 0 : (left ? -dx : dx);
        int dh = (dir == 3 || dir == 7) ? 0 : (top ? -dy : dy);
        Rect old=r;
        r.w=r.w+dw>0 ? r.w+dw : 1;
        r.h=r.h+dh>0 ? r.h+dh : 1;
        if (dw || dh) constrain_size(&r,&drag.hints,!dw);
        if (left) r.x+=old.w-r.w;
        if (top) r.y+=old.h-r.h;
    }
    keep_reachable(&r,available(c),false);
    if (resizing()) {
        drag.pending=r;
        if (!final) outline(drag.edges,c,r,drag.line);
        return;
    }
    c->normal = r;
    place(c);
}

static void drag_pointer(Client *c, int x, int y, bool final) {
    /* A release can carry a newer position, or it can follow a keyboard
     * adjustment with the pointer still in the same place. */
    if (drag.last_x==x && drag.last_y==y) return;
    drag.last_x=x;
    drag.last_y=y;
    drag_by(c,drag.start,x-drag.x,y-drag.y,final);
}

static void drag_key(XKeyEvent *key) {
    Client *c = resolve(&desk,drag.target);
    if (!c) return;
    Rect r=resizing() ? drag.pending : c->normal;
    int dx=10, dy=10;
    if (resizing() && (drag.hints.flags & PResizeInc)) {
        if (drag.hints.width_inc>1 && drag.hints.width_inc<=65535) dx=drag.hints.width_inc;
        if (drag.hints.height_inc>1 && drag.hints.height_inc<=65535) dy=drag.hints.height_inc;
    }
    switch (XLookupKeysym(key,0)) {
    case XK_Escape: cancel_drag(); break;
    case XK_Return: case XK_KP_Enter: commit_drag(); break;
    case XK_Left:  drag_by(c,r,-dx,0,false); break;
    case XK_Right: drag_by(c,r,dx,0,false); break;
    case XK_Up:    drag_by(c,r,0,-dy,false); break;
    case XK_Down:  drag_by(c,r,0,dy,false); break;
    }
}
