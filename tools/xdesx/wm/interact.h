/* Included by main.c after the X11 and geometry helpers. Interactive
 * placement belongs to one generation of a client and ends with its grabs. */
enum { MOVE = 8, KEY_SIZE, KEY_MOVE, CANCEL };
static struct {
    WindowKey target;
    Rect start, original, preferred;
    unsigned layout;
    bool moved;
    int direction, x, y;
    unsigned button;
    XSizeHints hints;
} drag;

static void finish_drag(bool cancel) {
    if (!drag.target.xid) return;
    Client *c = resolve(&desk,drag.target);
    if (cancel && c) {
        c->normal=drag.original;
        c->preferred=drag.preferred;
        c->layout=drag.layout;
        place(c);
        publish_state(c);
    }
    XUngrabPointer(display,CurrentTime);
    XUngrabKeyboard(display,CurrentTime);
    drag.target = (WindowKey){0};
}

static void begin_drag(Client *c, long direction, int x, int y, unsigned button) {
    if (direction == CANCEL) {
        if (resolve(&desk,drag.target) == c) finish_drag(true);
        return;
    }
    if (direction < 0 || direction > KEY_MOVE || drag.target.xid || (c->layout && (direction!=MOVE || (c->layout & FULL))) ||
        !focusable(c) || c != desk.active) return;
    if (XGrabKeyboard(display,root,False,GrabModeAsync,GrabModeAsync,CurrentTime) != GrabSuccess)
        return;
    if (XGrabPointer(display,root,False,ButtonReleaseMask|ButtonPressMask|PointerMotionMask,
            GrabModeAsync,GrabModeAsync,None,None,CurrentTime) != GrabSuccess) {
        XUngrabKeyboard(display,CurrentTime);
        return;
    }
    drag.target = c->key;
    drag.start=drag.original=c->normal;
    drag.layout=c->layout;
    drag.preferred=c->preferred;
    drag.moved=false;
    drag.direction = (int)direction;
    drag.button = button;
    drag.x = x;
    drag.y = y;
    if (direction < KEY_SIZE && button >= 1 && button <= 5) {
        /* The client releases its grab before requesting ours. A fast click
         * can have ended in this gap, leaving no ButtonRelease for the WM. */
        Window r, child;
        int rx, ry, wx, wy;
        unsigned mask;
        if (!XQueryPointer(display,root,&r,&child,&rx,&ry,&wx,&wy,&mask) ||
            !(mask & (Button1Mask << (button-1)))) {
            finish_drag(false);
            return;
        }
    }
    drag.hints=size_hints(c->key.xid);
}

static void drag_by(Client *c, Rect r, int dx, int dy) {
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
    c->preferred=(Rect){0};
    if (dir == MOVE || dir == KEY_MOVE) {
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
        constrain_size(&r,&drag.hints,!dw);
        if (left) r.x+=old.w-r.w;
        if (top) r.y+=old.h-r.h;
    }
    keep_reachable(&r,available(c),false);
    c->normal = r;
    place(c);
}

static void drag_key(XKeyEvent *key) {
    Client *c = resolve(&desk,drag.target);
    if (!c) return;
    switch (XLookupKeysym(key,0)) {
    case XK_Escape: finish_drag(true); break;
    case XK_Return: case XK_KP_Enter: finish_drag(false); break;
    case XK_Left:  drag_by(c,c->normal,-10,0); break;
    case XK_Right: drag_by(c,c->normal,10,0); break;
    case XK_Up:    drag_by(c,c->normal,0,-10); break;
    case XK_Down:  drag_by(c,c->normal,0,10); break;
    }
}
