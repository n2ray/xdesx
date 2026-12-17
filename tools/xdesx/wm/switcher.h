/* Alt+Tab. The list only marks a window. Releasing Alt activates it, so
 * passing over a window neither raises nor restores it. */
static struct {
    bool active;
    WindowKey chosen;
    Window list;
    int row, top, rows;                  /* row height, first visible index, visible count */
} cycle;

static Client *cycle_row(int index) {
    Client *c=cycle_client(&desk,NULL,false);
    while (c && index-->0) c=cycle_client(&desk,c,false);
    return c;
}

/* The server repaints an exposed list from its background pixmap. */
static void paint_switcher(void) {
    Client *chosen=resolve(&desk,cycle.chosen);
    int count=0,at=0;
    EACH(c) if (switchable(&desk,c)) {
        count++;
        if (chosen && newer(c,chosen)) at++;
    }
    if (!count) return;
    int pad=(6*panel_scale+50)/100, line=(panel_scale+50)/100;
    int h=cycle.row=(36*panel_scale+50)/100;
    int rows=(desk.work.h-2*pad)/h, w=480*panel_scale/100;
    rows=rows<1 ? 1 : rows>count ? count : rows;
    cycle.rows=rows;
    if (w>desk.work.w) w=desk.work.w;
    cycle.top=at-rows/2;
    if (cycle.top>count-rows) cycle.top=count-rows;
    if (cycle.top<0) cycle.top=0;
    Rect box={desk.work.x+(desk.work.w-w)/2,desk.work.y+(desk.work.h-rows*h-2*pad)/2,w,rows*h+2*pad};
    if (!cycle.list) {
        XSetWindowAttributes a={.override_redirect=True,.event_mask=ButtonPressMask};
        cycle.list=XCreateWindow(display,root,box.x,box.y,box.w,box.h,0,CopyFromParent,
                InputOutput,CopyFromParent,CWOverrideRedirect|CWEventMask,&a);
    } else XMoveResizeWindow(display,cycle.list,box.x,box.y,box.w,box.h);
    put(cycle.list,A(_XDESX_SWITCHER),XA_WINDOW,&cycle.chosen.xid,1);

    Pixmap pm=XCreatePixmap(display,root,box.w,box.h,DefaultDepth(display,DefaultScreen(display)));
    GC gc=XCreateGC(display,pm,0,NULL);
    XSetForeground(display,gc,dark?0x505359:0xc6c8ce);
    XFillRectangle(display,pm,gc,0,0,box.w,box.h);
    XSetForeground(display,gc,dark?0x303238:0xf8f8fa);
    XFillRectangle(display,pm,gc,line,line,box.w-2*line,box.h-2*line);
    Client *c=cycle_row(cycle.top);
    for (int i=0;c && i<rows;i++,c=cycle_client(&desk,c,false)) {
        int y=pad+i*h;
        unsigned long fg=c->iconic ? (dark?0xa9abb0:0x68696e) : (dark?0xeeeff2:0x19191b);
        if (c==chosen) {
            fg=0xffffff;
            XSetForeground(display,gc,0x2f6bc4);
            XFillRectangle(display,pm,gc,pad,y,box.w-2*pad,h);
        }
        char *text=window_title(c->key.xid);
        XClassHint hint={0};
        if (!text || !*text) XGetClassHint(display,c->key.xid,&hint);
        draw_text(pm,gc,hint.res_class ? hint.res_class : text,
                  (Rect){pad+h/3,y,box.w-2*(pad+h/3),h},h*.39,fg);
        if (hint.res_name) XFree(hint.res_name);
        if (hint.res_class) XFree(hint.res_class);
        if (text) XFree(text);
    }
    XSetWindowBackgroundPixmap(display,cycle.list,pm);
    XClearWindow(display,cycle.list);
    XMapRaised(display,cycle.list);
    XFreeGC(display,gc);
    XFreePixmap(display,pm);
}

static void end_cycle(bool cancel) {
    if (!cycle.active) return;
    Client *c=cancel ? NULL : resolve(&desk,cycle.chosen);
    if (cycle.list) XDestroyWindow(display,cycle.list);
    memset(&cycle,0,sizeof(cycle));
    XUngrabKeyboard(display,CurrentTime);
    if (c) focus(c,CurrentTime);
}

static bool alt_down(void) {
    char keys[32];
    XQueryKeymap(display,keys);
    KeyCode left=XKeysymToKeycode(display,XK_Alt_L), right=XKeysymToKeycode(display,XK_Alt_R);
    return (keys[left/8]&(1<<(left%8))) || (keys[right/8]&(1<<(right%8)));
}

static void switch_window(bool reverse) {
    Client *next=cycle_client(&desk,cycle.active ? resolve(&desk,cycle.chosen) : desk.active,reverse);
    if (!next) return;
    if (!cycle.active &&
            XGrabKeyboard(display,root,False,GrabModeAsync,GrabModeAsync,CurrentTime)!=GrabSuccess) return;
    cycle.active=true;
    cycle.chosen=next->key;
    /* A quick release may have reached the server before our active grab. */
    if (alt_down()) paint_switcher();
    else end_cycle(false);
}

/* True when the press picked a row. Any other press closes the list. */
static bool press_switcher(XButtonEvent *e) {
    if (!cycle.active) return false;
    bool inside=e->window==cycle.list;
    if (inside && (e->button==Button4 || e->button==Button5)) return true;
    int pad=(6*panel_scale+50)/100;
    int row=e->y<pad ? -1 : (e->y-pad)/cycle.row;
    Client *c=inside && e->button==Button1 && row>=0 && row<cycle.rows ? cycle_row(cycle.top+row) : NULL;
    if (c) cycle.chosen=c->key;
    end_cycle(!c);
    return inside;
}
