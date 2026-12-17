/* Keep the four narrow pixmaps at a fixed size for the duration of a drag.
 * Changing a window's size would make the compositor import new buffers on
 * every motion. A bounding shape clips each strip to the visible edge. */
typedef struct {
    Window window;
    Rect bounds;
} OutlineEdge;

static void outline_edge(OutlineEdge *edge, Window owner, Rect r, bool horizontal) {
    Rect old=edge->bounds;
    bool create=!edge->window;
    if (create) {
        XSetWindowAttributes a={.override_redirect=True,.background_pixel=0x398bf5};
        edge->window=XCreateWindow(display,root,r.x,r.y,
                has_shape && horizontal ? desk.screen.w : r.w,
                has_shape && !horizontal ? desk.screen.h : r.h,0,
                CopyFromParent,InputOutput,CopyFromParent,CWOverrideRedirect|CWBackPixel,&a);
        put(edge->window,A(_XDESX_RESIZE_PREVIEW),XA_WINDOW,&owner,1);
        if (has_shape)
            XShapeCombineRectangles(display,edge->window,ShapeInput,0,0,NULL,0,ShapeSet,Unsorted);
    }
    if (has_shape) {
        if (r.w!=old.w || r.h!=old.h) {
            XRectangle clip={0,0,r.w,r.h};
            XShapeCombineRectangles(display,edge->window,ShapeBounding,0,0,&clip,1,ShapeSet,Unsorted);
        }
        if (!create && (r.x!=old.x || r.y!=old.y)) XMoveWindow(display,edge->window,r.x,r.y);
    } else if (!create && memcmp(&r,&old,sizeof(r))) {
        XMoveResizeWindow(display,edge->window,r.x,r.y,r.w,r.h);
    }
    if (create) XMapRaised(display,edge->window);
    edge->bounds=r;
}

static void outline(OutlineEdge edges[4], Client *c, Rect r, int line) {
    int title=title_height(&desk,c);
    r.y-=title;
    r.h+=title;
    /* A window can straddle the screen. Clip the long axes here so the
     * strips can never require a pixmap larger than the corresponding output. */
    int x=r.x<0 ? 0 : r.x, y=r.y<0 ? 0 : r.y;
    int right=r.x+r.w, bottom=r.y+r.h;
    int w=(right>desk.screen.w ? desk.screen.w : right)-x;
    int h=(bottom>desk.screen.h ? desk.screen.h : bottom)-y;
    if (w<=0 || h<=0) return;
    Window owner=c->key.xid;
    outline_edge(edges+0,owner,(Rect){x,r.y,w,line},true);
    outline_edge(edges+1,owner,(Rect){x,bottom-line,w,line},true);
    outline_edge(edges+2,owner,(Rect){r.x,y,line,h},false);
    outline_edge(edges+3,owner,(Rect){right-line,y,line,h},false);
}
