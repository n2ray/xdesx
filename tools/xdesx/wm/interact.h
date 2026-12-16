/* Included by main.c after the X11 and geometry helpers. Interactive
 * placement belongs to one generation of a client and ends with its grabs. */
enum { MOVE = 8, KEY_SIZE, KEY_MOVE, CANCEL };
static struct {
    WindowKey target;
    Rect start;
    int direction, x, y;
    unsigned button;
    XSizeHints hints;
} drag;

static void finish_drag(bool cancel) {
    if (!drag.target.xid) return;
    Client *c = resolve(&desk,drag.target);
    if (cancel && c) {
        c->normal = drag.start;
        place(c);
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
    if (direction < 0 || direction > KEY_MOVE || drag.target.xid || c->layout ||
        !focusable(c) || c != desk.active) return;
    if (XGrabKeyboard(display,root,False,GrabModeAsync,GrabModeAsync,CurrentTime) != GrabSuccess)
        return;
    if (XGrabPointer(display,root,False,ButtonReleaseMask|ButtonPressMask|PointerMotionMask,
            GrabModeAsync,GrabModeAsync,None,None,CurrentTime) != GrabSuccess) {
        XUngrabKeyboard(display,CurrentTime);
        return;
    }
    drag.target = c->key;
    drag.start = c->normal;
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
    long supplied;
    if (!XGetWMNormalHints(display,c->key.xid,&drag.hints,&supplied)) drag.hints.flags = 0;
}

static int dimension(int value, int min, int max, int base, int inc) {
    if (min < 1 || min > 65535) min = 1;
    if (max < min || max > 65535) max = 65535;
    if (base < 0 || base > max) base = 0;
    if (value > max) value = max;
    if (inc > 1 && value > base) value -= (value-base)%inc;
    return value < min ? min : value;
}

static void drag_by(Client *c, Rect r, int dx, int dy) {
    int dir = drag.direction;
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
        XSizeHints *h = &drag.hints;
        int w = dimension(r.w+dw, h->flags & PMinSize ? h->min_width : 1,
                h->flags & PMaxSize ? h->max_width : 65535,
                h->flags & PBaseSize ? h->base_width : (h->flags & PMinSize ? h->min_width : 0),
                h->flags & PResizeInc ? h->width_inc : 1);
        int height = dimension(r.h+dh, h->flags & PMinSize ? h->min_height : 1,
                h->flags & PMaxSize ? h->max_height : 65535,
                h->flags & PBaseSize ? h->base_height : (h->flags & PMinSize ? h->min_height : 0),
                h->flags & PResizeInc ? h->height_inc : 1);
        if (left) r.x += r.w-w;
        if (top) r.y += r.h-height;
        r.w = w;
        r.h = height;
    }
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
