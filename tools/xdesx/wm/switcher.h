/* Alt+Tab. The cards only mark a window. Releasing Alt activates it, so
 * passing over a window neither raises nor restores it. */
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xrender.h>

static struct {
    bool active;
    WindowKey chosen;
    Window list;
    int w, h, cols, top, shown;          /* card size, first visible index, visible count */
} cycle;

static int px(int size) { return (size*panel_scale+50)/100; }

static Client *cycle_card(int index) {
    Client *c=cycle_client(&desk,NULL,false);
    while (c && index-->0) c=cycle_client(&desk,c,false);
    return c;
}

static void drop_thumb(Client *c) {
    if (c->thumb) XFreePixmap(display,c->thumb);
    c->thumb=None;
}

/* A small picture of the window without its shadow. Halving averages every
 * pixel, a single bilinear step would skip most of a large window. Needs the
 * redirected contents, so there is none without our compositor. */
static void take_thumb(Client *c) {
    XWindowAttributes a;
    if (!smooth_frames || !XGetWindowAttributes(display,c->key.xid,&a) || a.map_state!=IsViewable) return;
    Pixmap content=XCompositeNameWindowPixmap(display,c->key.xid);
    Window r;
    int x,y;
    unsigned w,h,border,depth;
    if (!XGetGeometry(display,content,&r,&x,&y,&w,&h,&border,&depth)) return;
    XRenderPictFormat *from=XRenderFindVisualFormat(display,a.visual);
    XRenderPictFormat *to=XRenderFindVisualFormat(display,DefaultVisual(display,DefaultScreen(display)));
    x=c->shadow.left;
    y=c->shadow.top;
    int sw=(int)w-x-c->shadow.right, sh=(int)h-y-c->shadow.bottom;
    if (!from || !to || sw<1 || sh<1) { XFreePixmap(display,content); return; }
    int tw=px(208), th=px(130);
    if ((int64_t)sw*th>(int64_t)sh*tw) th=(int)((int64_t)sh*tw/sw);
    else tw=(int)((int64_t)sw*th/sh);
    if (tw>sw) { tw=sw; th=sh; }
    if (tw<1) tw=1;
    if (th<1) th=1;
    Pixmap pm=None;
    Picture src=XRenderCreatePicture(display,content,from,0,NULL);
    XFreePixmap(display,content);
    for (bool done=false;!done;) {
        int nw=sw/2>tw ? sw/2 : tw, nh=sh/2>th ? sh/2 : th;
        done=nw==tw && nh==th;
        pm=XCreatePixmap(display,root,nw,nh,DefaultDepth(display,DefaultScreen(display)));
        Picture next=XRenderCreatePicture(display,pm,to,0,NULL);
        const XRenderColor back={0x8080,0x8080,0x8080,0xffff}; /* below translucent windows */
        XRenderFillRectangle(display,PictOpSrc,next,&back,0,0,nw,nh);
        XTransform scale={{{XDoubleToFixed((double)sw/nw),0,XDoubleToFixed(x)},
                           {0,XDoubleToFixed((double)sh/nh),XDoubleToFixed(y)},
                           {0,0,XDoubleToFixed(1)}}};
        XRenderSetPictureTransform(display,src,&scale);
        XRenderSetPictureFilter(display,src,FilterBilinear,NULL,0);
        XRenderComposite(display,PictOpOver,src,None,next,0,0,0,0,0,0,nw,nh);
        XRenderFreePicture(display,src);
        src=next;
        x=y=0;
        sw=nw;
        sh=nh;
        if (!done) XFreePixmap(display,pm);
    }
    XRenderFreePicture(display,src);
    drop_thumb(c);
    c->thumb=pm;
    c->thumb_w=tw;
    c->thumb_h=th;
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
    int pad=px(12), line=px(1), name=px(34);
    cycle.w=px(232);
    cycle.h=px(12+130)+name;
    if (cycle.w>desk.work.w-2*pad) cycle.w=desk.work.w>2*pad ? desk.work.w-2*pad : 1;
    int cols=(desk.work.w-2*pad)/cycle.w, rows=(desk.work.h-2*pad)/cycle.h;
    if (cols>count) cols=count;
    if (cols<1) cols=1;
    int all=(count+cols-1)/cols;
    rows=rows<1 ? 1 : rows>all ? all : rows;
    int first=at/cols-rows/2;
    if (first>all-rows) first=all-rows;
    if (first<0) first=0;
    cycle.cols=cols;
    cycle.top=first*cols;
    cycle.shown=count-cycle.top<rows*cols ? count-cycle.top : rows*cols;
    Rect box={0,0,cols*cycle.w+2*pad,rows*cycle.h+2*pad};
    box.x=desk.work.x+(desk.work.w-box.w)/2;
    box.y=desk.work.y+(desk.work.h-box.h)/2;
    if (!cycle.list) {
        XSetWindowAttributes a={.override_redirect=True,.event_mask=ButtonPressMask};
        cycle.list=XCreateWindow(display,root,box.x,box.y,box.w,box.h,0,CopyFromParent,
                InputOutput,CopyFromParent,CWOverrideRedirect|CWEventMask,&a);
    } else XMoveResizeWindow(display,cycle.list,box.x,box.y,box.w,box.h);
    put(cycle.list,A(_XDESX_SWITCHER),XA_WINDOW,&cycle.chosen.xid,1);

    Pixmap pm=XCreatePixmap(display,root,box.w,box.h,DefaultDepth(display,DefaultScreen(display)));
    GC gc=XCreateGC(display,pm,0,NULL);
    const WindowTheme *theme=&window_themes[dark];
    const unsigned long edge=theme->edge;
    int radius=px(WINDOW_RADIUS);
    XSetForeground(display,gc,edge);
    XFillRectangle(display,pm,gc,0,0,box.w,box.h);
    fill_round(pm,gc,(Rect){line,line,box.w-2*line,box.h-2*line},radius-line,theme->active);
    if (has_shape) {
        XRectangle rows[97]; /* two corners of up to 48 rows at 400% */
        for (int y=0;y<radius;y++) {
            int inset=corner_inset(radius,y);
            rows[y]=(XRectangle){inset,y,box.w-2*inset,1};
            rows[2*radius-y]=(XRectangle){inset,box.h-1-y,box.w-2*inset,1};
        }
        rows[radius]=(XRectangle){0,radius,box.w,box.h-2*radius};
        XShapeCombineRectangles(display,cycle.list,ShapeBounding,0,0,rows,2*radius+1,ShapeSet,YSorted);
    }
    Client *c=cycle_card(cycle.top);
    for (int i=0;c && i<cycle.shown;i++,c=cycle_client(&desk,c,false)) {
        Rect card={pad+i%cols*cycle.w,pad+i/cols*cycle.h,cycle.w,cycle.h};
        unsigned long fg=c->iconic ? theme->muted : theme->ink;
        if (c==chosen) {
            fg=theme->on_selection;
            fill_round(pm,gc,card,px(8),theme->selection);
        }
        char *text=window_title(c->key.xid);
        XClassHint hint={0};
        if (!text || !*text) XGetClassHint(display,c->key.xid,&hint);
        const char *label=hint.res_class ? hint.res_class : text;
        if (!c->thumb && !c->iconic) take_thumb(c);
        Rect view={card.x+px(12),card.y+px(12),cycle.w-2*px(12),px(130)};
        if (c->thumb) {
            int x=view.x+(view.w-c->thumb_w)/2, y=view.y+(view.h-c->thumb_h)/2;
            XSetForeground(display,gc,edge);
            XFillRectangle(display,pm,gc,x-line,y-line,c->thumb_w+2*line,c->thumb_h+2*line);
            XCopyArea(display,c->thumb,pm,gc,0,0,c->thumb_w,c->thumb_h,x,y);
        } else {
            /* Never shown since it was opened minimized, or no compositor. */
            fill_round(pm,gc,view,px(6),theme->thumbnail);
            draw_text(pm,gc,label,(Rect){view.x+px(10),view.y,view.w-2*px(10),view.h},px(18),
                      theme->muted,true);
        }
        draw_text(pm,gc,label,(Rect){view.x,view.y+view.h,view.w,name},px(13),fg,true);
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

/* Minimized windows keep the picture taken when they went away. */
static void drop_thumbs(void) {
    EACH(c) if (!c->iconic) drop_thumb(c);
}

static void end_cycle(bool cancel) {
    if (!cycle.active) return;
    Client *c=cancel ? NULL : resolve(&desk,cycle.chosen);
    if (cycle.list) XDestroyWindow(display,cycle.list);
    memset(&cycle,0,sizeof(cycle));
    drop_thumbs();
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
    if (!cycle.active) drop_thumbs();
    cycle.active=true;
    cycle.chosen=next->key;
    /* A quick release may have reached the server before our active grab. */
    if (alt_down()) paint_switcher();
    else end_cycle(false);
}

/* True when the press picked a card. Any other press closes the list. */
static bool press_switcher(XButtonEvent *e) {
    if (!cycle.active) return false;
    bool inside=e->window==cycle.list;
    if (inside && (e->button==Button4 || e->button==Button5)) return true;
    int x=e->x-px(12), y=e->y-px(12);
    int at=x<0 || y<0 || !cycle.w || x/cycle.w>=cycle.cols ? cycle.shown : y/cycle.h*cycle.cols+x/cycle.w;
    Client *c=inside && e->button==Button1 && at<cycle.shown ? cycle_card(cycle.top+at) : NULL;
    if (c) cycle.chosen=c->key;
    end_cycle(!c);
    return inside;
}
