/* A reference consumer for the window pixels supplied by X Composite.
 * Nothing is read back to the CPU. The only output is the X overlay; Android
 * buffer export and display ownership belong to a later consumer. */
#include "layers.h"
#include <X11/Xatom.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct Layer {
    struct Layer *next;
    Window window, below;
    int x, y, width, height, border;
    Pixmap pixmap;
    Picture picture;
    Damage damage;
    XserverRegion shape;
} Layer;

struct Layers {
    Display *d;
    Window root, overlay;
    Atom selection, wallpaper;
    int damage_event, shape_event, width, height;
    Layer *bottom;
    Picture output, canvas, background;
    XRenderPictFormat *format;
    XserverRegion dirty, scratch;
    bool pending, reorder;
};

static Layer *lookup(Layers *s, Window w) {
    for (Layer *p=s->bottom; p; p=p->next) if (p->window==w) return p;
    return NULL;
}

static void invalidate(Layers *s, int x, int y, int width, int height) {
    XRectangle rect = {x, y, width, height};
    XFixesSetRegion(s->d,s->scratch,&rect,1);
    XFixesUnionRegion(s->d,s->dirty,s->dirty,s->scratch);
    s->pending = true;
}

static void footprint(Layers *s, const Layer *p) {
    invalidate(s,p->x,p->y,p->width,p->height);
}

/* Server requests on this connection execute in order. A previous frame can
 * still use its Picture until its composite request has run. The Damage ID is
 * specific to this pixmap lifetime, so a late event cannot dirty a new map. */
static void retire(Layers *s, Window w) {
    Layer **link = &s->bottom;
    while (*link && (*link)->window != w) link=&(*link)->next;
    if (!*link) return;
    Layer *p = *link;
    *link = p->next;
    footprint(s,p);
    if (p->shape) XFixesDestroyRegion(s->d,p->shape);
    XDamageDestroy(s->d,p->damage);
    XRenderFreePicture(s->d,p->picture);
    XFreePixmap(s->d,p->pixmap);
    free(p);
}

/* An RGB backing pixmap is rectangular even when a client has cut holes
 * out of its X bounding shape. Keep the shape local so moves do not re-query it. */
static void read_shape(Layers *s, Layer *p) {
    int count = 0, ordering;
    XRectangle *rects = XShapeGetRectangles(s->d,p->window,ShapeBounding,&count,&ordering);
    if (p->shape) XFixesDestroyRegion(s->d,p->shape);
    bool full = count==1 && rects && rects->x == -p->border && rects->y == -p->border &&
                rects->width == p->width && rects->height == p->height;
    p->shape = full ? None : XFixesCreateRegion(s->d,rects,count);
    if (rects) XFree(rects);
}

static void track(Layers *s, Window w) {
    if (w == s->overlay || w == s->root) return;
    retire(s,w);
    XWindowAttributes a;
    if (!XGetWindowAttributes(s->d,w,&a) || a.class==InputOnly || a.map_state!=IsViewable) return;
    XRenderPictFormat *format = XRenderFindVisualFormat(s->d,a.visual);
    if (!format) return;
    /* Include override-redirect menus and tooltips, independently of the WM's
     * task list. InputOnly windows never have drawable contents. */
    Pixmap pix = XCompositeNameWindowPixmap(s->d,w);
    Window root;
    int x, y;
    unsigned width, height, border, depth;
    if (!XGetGeometry(s->d,pix,&root,&x,&y,&width,&height,&border,&depth)) {
        /* An unmap/destroy overtook NameWindowPixmap. No resource was allocated. */
        return;
    }
    Layer *p = calloc(1,sizeof(*p));
    if (!p) exit(1);
    p->window = w;
    p->x = a.x;
    p->y = a.y;
    p->width = width;
    p->height = height;
    p->border = a.border_width;
    p->pixmap = pix;
    XShapeSelectInput(s->d,w,ShapeNotifyMask);
    read_shape(s,p);
    p->picture = XRenderCreatePicture(s->d,pix,format,0,NULL);
    p->damage = XDamageCreate(s->d,pix,XDamageReportNonEmpty);
    p->next = s->bottom;
    s->bottom = p;
    s->reorder = true;
    footprint(s,p);
}

/* Rebuild only when mapping or stacking changes. Position and content updates
 * normally reuse the same named pixmap, picture and damage subscription. */
static void order(Layers *s) {
    Window r, parent, *children = NULL;
    unsigned count;
    if (!XQueryTree(s->d,s->root,&r,&parent,&children,&count)) return;
    Layer *sorted = NULL, **tail = &sorted;
    for (unsigned i=0; i<count; i++) {
        Layer **cur = &s->bottom;
        while (*cur && (*cur)->window != children[i]) cur = &(*cur)->next;
        if (!*cur) continue;
        Layer *p = *cur;
        *cur = p->next;
        p->below = i ? children[i-1] : None;
        *tail = p;
        tail = &p->next;
    }
    if (children) XFree(children);
    /* A destroy can arrive between queuing the paint and querying the tree. */
    while (s->bottom) retire(s,s->bottom->window);
    *tail = NULL;
    s->bottom = sorted;
    s->reorder = false;
}

static void wallpaper(Layers *s) {
    if (s->background) XRenderFreePicture(s->d,s->background);
    s->background = None;
    Atom type;
    int bits;
    unsigned long count, bytes;
    unsigned char *data = NULL;
    if (XGetWindowProperty(s->d,s->root,s->wallpaper,0,1,False,XA_PIXMAP,
            &type,&bits,&count,&bytes,&data)==Success && type==XA_PIXMAP && bits==32 && count==1) {
        Pixmap pix = *(unsigned long *)data;
        Window r;
        int x,y;
        unsigned w,h,b,depth;
        if (pix && XGetGeometry(s->d,pix,&r,&x,&y,&w,&h,&b,&depth) && depth==(unsigned)s->format->depth) {
            /* The panel also uses a repeating 1x1 pixmap for solid colours. */
            XRenderPictureAttributes attrs = {.repeat=True};
            s->background = XRenderCreatePicture(s->d,pix,s->format,CPRepeat,&attrs);
        }
    }
    if (data) XFree(data);
    invalidate(s,0,0,s->width,s->height);
}

static void resize(Layers *s, int w, int h) {
    if (s->canvas) XRenderFreePicture(s->d,s->canvas);
    Pixmap canvas = XCreatePixmap(s->d,s->root,w,h,s->format->depth);
    s->canvas = XRenderCreatePicture(s->d,canvas,s->format,0,NULL);
    XFreePixmap(s->d,canvas); /* the Picture retains it */
    s->width = w;
    s->height = h;
    invalidate(s,0,0,w,h);
}

void layers_present(Layers *s) {
    if (!s->pending) return;
    if (s->reorder) order(s);
    Display *d = s->d;
    XFixesSetPictureClipRegion(d,s->canvas,0,0,s->dirty);
    XFixesSetPictureClipRegion(d,s->output,0,0,s->dirty);
    if (s->background) {
        XRenderComposite(d,PictOpSrc,s->background,None,s->canvas,0,0,0,0,0,0,s->width,s->height);
    } else {
        XRenderColor bg = {0,0,0,0xffff};
        XRenderFillRectangle(d,PictOpSrc,s->canvas,&bg,0,0,s->width,s->height);
    }
    for (Layer *p=s->bottom; p; p=p->next) {
        if (p->shape) {
            XFixesCopyRegion(d,s->scratch,p->shape);
            XFixesTranslateRegion(d,s->scratch,p->x+p->border,p->y+p->border);
            XFixesIntersectRegion(d,s->scratch,s->scratch,s->dirty);
            XFixesSetPictureClipRegion(d,s->canvas,0,0,s->scratch);
        }
        XRenderComposite(d,PictOpOver,p->picture,None,s->canvas,0,0,0,0,p->x,p->y,p->width,p->height);
        if (p->shape) XFixesSetPictureClipRegion(d,s->canvas,0,0,s->dirty);
    }
    XRenderComposite(d,PictOpSrc,s->canvas,None,s->output,0,0,0,0,0,0,s->width,s->height);
    XFixesSetRegion(d,s->dirty,NULL,0);
    s->pending = false;
    XFlush(d);
}

Layers *layers_event(Layers *s, XEvent *e) {
    if (e->xany.send_event) return s;
    if (e->type == SelectionClear && e->xselectionclear.selection == s->selection) {
        /* Only the preview relinquishes ownership. Keep the X session,
         * window policy, and app connections alive. */
        while (s->bottom) {
            XShapeSelectInput(s->d,s->bottom->window,NoEventMask);
            retire(s,s->bottom->window);
        }
        XRenderFreePicture(s->d,s->canvas);
        XRenderFreePicture(s->d,s->output);
        if (s->background) XRenderFreePicture(s->d,s->background);
        XFixesDestroyRegion(s->d,s->scratch);
        XFixesDestroyRegion(s->d,s->dirty);
        XCompositeUnredirectSubwindows(s->d,s->root,CompositeRedirectManual);
        XCompositeReleaseOverlayWindow(s->d,s->root);
        XClearArea(s->d,s->root,0,0,0,0,True);
        XFlush(s->d);
        free(s);
        return NULL;
    }
    if (e->type == s->shape_event + ShapeNotify) {
        XShapeEvent *shape = (XShapeEvent *)e;
        Layer *p = lookup(s,shape->window);
        if (p && shape->kind==ShapeBounding) {
            read_shape(s,p);
            footprint(s,p);
        }
        return s;
    }
    if (e->type == s->damage_event + XDamageNotify) {
        XDamageNotifyEvent *change = (XDamageNotifyEvent *)e;
        for (Layer *p=s->bottom; p; p=p->next) {
            if (p->damage != change->damage || p->pixmap != change->drawable) continue;
            XDamageSubtract(s->d,p->damage,None,s->scratch);
            XFixesTranslateRegion(s->d,s->scratch,p->x,p->y);
            XFixesUnionRegion(s->d,s->dirty,s->dirty,s->scratch);
            s->pending = true;
            break;
        }
        return s;
    }
    switch (e->type) {
    case MapNotify:
        track(s,e->xmap.window);
        break;
    case UnmapNotify:
        retire(s,e->xunmap.window);
        break;
    case DestroyNotify:
        retire(s,e->xdestroywindow.window);
        break;
    case ReparentNotify:
        if (e->xreparent.parent == s->root) track(s,e->xreparent.window);
        else retire(s,e->xreparent.window);
        break;
    case ConfigureNotify: {
        XConfigureEvent *q = &e->xconfigure;
        if (q->window == s->root) {
            resize(s,q->width,q->height);
            break;
        }
        Layer *p = lookup(s,q->window);
        if (!p) break;
        if (p->width != q->width+2*q->border_width || p->height != q->height+2*q->border_width ||
            p->border != q->border_width) {
            track(s,q->window);
            break;
        }
        footprint(s,p);
        p->x = q->x;
        p->y = q->y;
        if (p->below != q->above) s->reorder = true;
        footprint(s,p);
        break;
    }
    case CirculateNotify:
        s->reorder = true;
        invalidate(s,0,0,s->width,s->height);
        break;
    case PropertyNotify:
        if (e->xproperty.window==s->root && e->xproperty.atom==s->wallpaper) wallpaper(s);
        break;
    case Expose:
        if (e->xexpose.window==s->overlay)
            invalidate(s,e->xexpose.x,e->xexpose.y,e->xexpose.width,e->xexpose.height);
        break;
    }
    return s;
}

/* Only used during the synchronous ownership check, before acknowledging
 * startup. An X error here must trigger the session's normal fallback. */
static bool failed;
static int startup_error(Display *d, XErrorEvent *e) {
    (void)d;
    fprintf(stderr,"xdesx-wm: layer setup failed (request %u, error %u)\n",e->request_code,e->error_code);
    failed = true;
    return 0;
}

Layers *layers_start(Display *display, Window owner) {
    int event, error, major, minor;
    int damage, shape;
    if (!XCompositeQueryExtension(display,&event,&error) ||
        !XCompositeQueryVersion(display,&major,&minor) || (major==0 && minor<3) ||
        !XDamageQueryExtension(display,&damage,&error) || !XDamageQueryVersion(display,&major,&minor) ||
        !XFixesQueryExtension(display,&event,&error) || !XFixesQueryVersion(display,&major,&minor) ||
        major<2 || !XShapeQueryExtension(display,&shape,&error) || !XRenderQueryExtension(display,&event,&error)) return NULL;
    int screen = DefaultScreen(display);
    Window root = RootWindow(display,screen);
    char cm[64];
    snprintf(cm,sizeof(cm),"_NET_WM_CM_S%d",screen);
    Atom selection = XInternAtom(display,cm,False);
    if (XGetSelectionOwner(display,selection)!=None) return NULL;
    Layers *s = calloc(1,sizeof(*s));
    if (!s) return NULL;
    s->d = display;
    s->root = root;
    s->damage_event = damage;
    s->shape_event = shape;
    s->selection = selection;
    s->wallpaper = XInternAtom(display,"_XROOTPMAP_ID",False);
    s->format = XRenderFindVisualFormat(display,DefaultVisual(display,screen));
    if (!s->format) { free(s); return NULL; }

    XSync(display,False);
    failed = false;
    XErrorHandler previous = XSetErrorHandler(startup_error);
    XCompositeRedirectSubwindows(display,root,CompositeRedirectManual);
    XSync(display,False);
    if (!failed) {
        s->overlay = XCompositeGetOverlayWindow(display,root);
        s->dirty = XFixesCreateRegion(display,NULL,0);
        s->scratch = XFixesCreateRegion(display,NULL,0);
        XFixesSetWindowShapeRegion(display,s->overlay,ShapeInput,0,0,s->scratch);
        XSelectInput(display,s->overlay,ExposureMask);
        s->output = XRenderCreatePicture(display,s->overlay,s->format,0,NULL);
        resize(s,DisplayWidth(display,screen),DisplayHeight(display,screen));
        XSync(display,False);
    }
    XSetErrorHandler(previous);
    if (failed) { free(s); return NULL; }
    wallpaper(s);
    Window r, parent, *children = NULL;
    unsigned n;
    if (!XQueryTree(display,root,&r,&parent,&children,&n)) { free(s); return NULL; }
    for (unsigned i=0; i<n; i++) track(s,children[i]);
    if (children) XFree(children);
    layers_present(s);
    XSetSelectionOwner(display,selection,owner,CurrentTime);
    if (XGetSelectionOwner(display,selection)!=owner) return NULL;
    return s;
}
