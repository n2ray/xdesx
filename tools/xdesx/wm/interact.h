/* Included by main.c after the X11 and geometry helpers. Interactive
 * placement belongs to one generation of a client and ends with its grabs. */
#include "outline.h"
enum { MOVE = 8, KEY_SIZE, KEY_MOVE, CANCEL };
static struct {
    WindowKey target;
    Rect start, original, preferred, pending;
    OutlineEdge edges[4];
    int line;
    unsigned layout, snap;               /* before the drag, under the pointer */
    bool moved;
    int direction, x, y, last_x, last_y;
    unsigned button;
    uint32_t finger;
    XSizeHints hints;
} drag;

static void hide_outline(void) {
    for (int i=0;i<4;i++)
        if (drag.edges[i].window) XDestroyWindow(display,drag.edges[i].window);
    memset(drag.edges,0,sizeof(drag.edges));
}

/* Focus, layout and output changes can interrupt a resize. Only an explicit
 * acceptance should commit the outline to the application. */
static void end_drag(void) {
    if (!drag.target.xid) return;
    hide_outline();
    if (!drag.finger) {
        XUngrabPointer(display,CurrentTime);
        XUngrabKeyboard(display,CurrentTime);
    }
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

static void drag_origin(Client *c, long direction, int x, int y, unsigned button) {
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
    drag_origin(c,direction,x,y,button);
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

/* Pull an edge that comes near the work area's edge onto it. */
static int magnet(int at, int size, int from, int to) {
    int reach=(8*panel_scale+50)/100;
    if (abs(at-from)<=reach) return from;
    if (abs(at+size-to)<=reach) return to-size;
    return at;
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
        if (dir == MOVE) {
            /* Align what is visible: the title, but not an application's shadow. */
            Insets s=c->shadow;
            Rect work=desk.work;
            int title=title_height(&desk,c);
            r.x=magnet(r.x+s.left,r.w-s.left-s.right,work.x,work.x+work.w)-s.left;
            r.y=magnet(r.y-title+s.top,r.h+title-s.top-s.bottom,work.y,work.y+work.h)+title-s.top;
        }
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
    if (resizing()) {
        keep_reachable(&r,available(c),false);
        drag.pending=r;
        if (!final) outline(drag.edges,c,r,drag.line);
        return;
    }
    keep_moved(&r,available(c));
    c->normal = r;
    place(c);
}

/* Where a window dropped here goes: a half, a quarter near the corners, or
 * the whole work area along the top. */
static unsigned snap_target(int x, int y) {
    Rect w=desk.work;
    int edge=(panel_scale*6+50)/100, corner=w.h/4;
    unsigned side=x<=w.x+edge ? TILE_LEFT : x>=w.x+w.w-edge-1 ? TILE_RIGHT : 0;
    if (!side) return y<=w.y+edge ? MAX_H|MAX_V : 0;
    return side | (y<w.y+corner ? TILE_TOP : y>=w.y+w.h-corner ? TILE_BOTTOM : 0);
}

static void preview_snap(Client *c, int x, int y) {
    unsigned target=drag.moved && !c->dialog ? snap_target(x,y) : 0;
    if (target==drag.snap) return;
    drag.snap=target;
    if (!target) {
        hide_outline();
        return;
    }
    Client shown=*c;
    shown.layout=target;
    outline(drag.edges,&shown,geometry(&desk,&shown),drag.line);
}

static void drag_pointer(Client *c, int x, int y, bool final) {
    /* A release can carry a newer position, or it can follow a keyboard
     * adjustment with the pointer still in the same place. */
    if (drag.last_x==x && drag.last_y==y) return;
    drag.last_x=x;
    drag.last_y=y;
    drag_by(c,drag.start,x-drag.x,y-drag.y,final);
    if (drag.direction==MOVE) preview_snap(c,x,y);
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
