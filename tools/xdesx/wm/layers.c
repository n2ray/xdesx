/* Keep the X overlay as the fallback. Android must acknowledge an entire
 * visible stack before its windows can disappear from that overlay. */
#define _POSIX_C_SOURCE 200809L
#include "layers.h"
#include "corner-paint.h"
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#if defined(__ANDROID__) || defined(XDESX_HOST_LIVE)
#define LIVE_OUTPUT 1
#include "live-output.h"
#include "live-protocol.h"
#include <poll.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>
#endif
#endif

typedef struct Layer {
    struct Layer *next;
    Window window, below;
    int x, y, width, height, border;
    uint32_t generation;
    uint64_t version;
    bool opaque, on_root, deferred;
    int opaque_radius; /* -1 for a client-supplied shape, else WM bottom radius. */
    Pixmap pixmap;
    Picture picture;
    Damage damage;
    XserverRegion shape, edge, cutout, arcs;
    CornerPaint corners;
    XRenderColor outline;
#ifdef LIVE_OUTPUT
    LiveDamage history;
    uint32_t proxy, pair_id, paired_title;
    Window frame_for;
#endif
} Layer;

struct Layers {
    Display *d;
    Window root, overlay;
    Atom selection, wallpaper, frame_style;
    int damage_event, shape_event, width, height;
    Layer *bottom;
    bool (*is_desktop)(Window);
    Picture output, canvas, background;
    XRenderPictFormat *format;
    XserverRegion dirty, scratch;
    uint32_t serial;
    bool pending, reorder, independent, backdrop, root_damage;
#ifdef LIVE_OUTPUT
    Atom status, proxy_key, frame_for;
    LiveOutput *live;
    bool prefer_damage, changed, requested, layout_changed, partial, gpu;
    uint32_t wallpaper_id;
    uint64_t blocked_bytes;
    unsigned retries;
    int64_t retry_at;
#endif
};

static Layer *lookup(Layers *s, Window w) {
    for (Layer *p=s->bottom; p; p=p->next) if (p->window==w) return p;
    return NULL;
}

static void dirty_rect(Layers *s, int x, int y, int width, int height) {
    XRectangle rect = {x, y, width, height};
    XFixesSetRegion(s->d,s->scratch,&rect,1);
    XFixesUnionRegion(s->d,s->dirty,s->dirty,s->scratch);
}

static void invalidate(Layers *s, int x, int y, int width, int height) {
    s->pending = true;
    if (!s->independent) dirty_rect(s,x,y,width,height);
}

static void footprint(Layers *s, const Layer *p) {
    if (s->independent && p->on_root) {
        dirty_rect(s,p->x,p->y,p->width,p->height);
        s->root_damage = true;
    }
#ifdef LIVE_OUTPUT
    s->layout_changed = true;
#endif
    invalidate(s,p->x,p->y,p->width,p->height);
}

/* Supersample only the small corner tiles, once per geometry. A colour or
 * focus change reuses the A8 coverage, as do moves and content updates. */
static Picture corner_mask(Display *d, Window root, int radius, int stroke, bool top) {
    int side=2*radius;
    XRenderPictFormat *alpha=XRenderFindStandardFormat(d,PictStandardA8);
    if (!alpha) return None;
    XImage *img=XCreateImage(d,DefaultVisual(d,DefaultScreen(d)),8,ZPixmap,0,NULL,side,side,8,0);
    if (!img) return None;
    img->data=calloc(side,img->bytes_per_line);
    if (!img->data) { XDestroyImage(img); return None; }
    enum { S=8 };
    int outer=2*S*radius, inner=2*S*(radius>stroke ? radius-stroke : 0);
    for (int row=0; row<radius; ++row) for (int x=0; x<radius; ++x) {
        int inside=0, border=0;
        for (int sy=0;sy<S;sy++) for (int sx=0;sx<S;sx++) {
            int dx=outer-2*(S*x+sx)-1, dy=outer-2*(S*row+sy)-1;
            int dist=dx*dx+dy*dy;
            if (dist<inner*inner) ++inside;
            else if (dist<outer*outer) ++border;
        }
        /* The second Over pass leaves (1 - border) of the first pass.
         * Normalize so each final pixel contains exactly the sampled areas
         * of client, stroke and background, including translucent clients. */
        int available=S*S-border;
        int content=available ? (inside*255+available/2)/available : 0;
        int line=(border*255+S*S/2)/(S*S);
        int y=top ? row : radius-row-1;
        XPutPixel(img,x,y,content);
        XPutPixel(img,side-1-x,y,content);
        XPutPixel(img,x,y+radius,line);
        XPutPixel(img,side-1-x,y+radius,line);
    }
    Pixmap map=XCreatePixmap(d,root,side,side,8);
    GC gc=XCreateGC(d,map,0,NULL);
    XPutImage(d,map,gc,img,0,0,0,0,side,side);
    XFreeGC(d,gc);
    XDestroyImage(img);
    Picture mask=XRenderCreatePicture(d,map,alpha,0,NULL);
    XFreePixmap(d,map);
    return mask;
}

static void release_corners(Display *d, CornerPaint *c) {
    if (c->mask) XRenderFreePicture(d,c->mask);
    if (c->ink) XRenderFreePicture(d,c->ink);
    *c=(CornerPaint){0};
}

static void frame_regions(Layers *s, Layer *p, int r, int stroke, bool top) {
    Display *d=s->d;
    CornerPaint *c=&p->corners;
    if (r!=c->radius || stroke!=c->stroke || top!=c->top) {
        release_corners(d,c);
        if (r) *c=(CornerPaint){.mask=corner_mask(d,s->root,r,stroke,top),
                                .radius=r,.stroke=stroke,.top=top};
    }
    if (!p->shape) {
        XRectangle rect={0,0,p->width,p->height};
        p->shape=XFixesCreateRegion(d,&rect,1);
    }
    if (c->mask) {
        if (c->ink) XRenderFreePicture(d,c->ink);
        c->ink=XRenderCreateSolidFill(d,&p->outline);
        int y=top ? 0 : p->height-r;
        XRectangle corners[]={{0,y,r,r},{p->width-r,y,r,r}};
        p->arcs=XFixesCreateRegion(d,corners,2);
        XFixesIntersectRegion(d,p->arcs,p->arcs,p->shape);
        XFixesSubtractRegion(d,p->shape,p->shape,p->arcs);
    }
    XRectangle rect={stroke,top ? stroke : 0,p->width-2*stroke,p->height-stroke};
    p->edge=XFixesCreateRegion(d,&rect,1);
    XFixesSubtractRegion(d,p->edge,p->shape,p->edge);
}

/* Server requests on this connection execute in order. A previous frame can
 * still use its Picture until its composite request has run. The Damage ID is
 * specific to this pixmap lifetime, so a late event cannot dirty a new map. */
static void release_shape(Display *d, Layer *p) {
#ifdef LIVE_OUTPUT
    live_reset_damage(d,&p->history);
#endif
    if (p->shape) XFixesDestroyRegion(d,p->shape);
    if (p->edge) XFixesDestroyRegion(d,p->edge);
    if (p->cutout) XFixesDestroyRegion(d,p->cutout);
    if (p->arcs) XFixesDestroyRegion(d,p->arcs);
    p->shape = p->edge = p->cutout = p->arcs = None;
}

static void retire(Layers *s, Window w) {
    Layer **link = &s->bottom;
    while (*link && (*link)->window != w) link=&(*link)->next;
    if (!*link) return;
    Layer *p = *link;
    *link = p->next;
#ifdef LIVE_OUTPUT
    /* Removing an intervening window can reunite the desktop prefix. */
    if (!p->on_root && p->next && s->is_desktop(p->next->window)) s->reorder = true;
#endif
    footprint(s,p);
    release_shape(s->d,p);
    release_corners(s->d,&p->corners);
    XDamageDestroy(s->d,p->damage);
    XRenderFreePicture(s->d,p->picture);
    XFreePixmap(s->d,p->pixmap);
    free(p);
}

static void read_shape(Layers *s, Layer *p) {
    Display *d=s->d;
    release_shape(d,p);
    int count=0,ordering;
    XRectangle *rects=XShapeGetRectangles(d,p->window,ShapeBounding,&count,&ordering);
    bool full=count==1 && rects && rects->x==-p->border && rects->y==-p->border &&
              rects->width==p->width && rects->height==p->height;
    p->opaque_radius=full ? 0 : -1;
    if (!full) {
        p->shape=XFixesCreateRegion(d,rects,count);
        if (p->border) XFixesTranslateRegion(d,p->shape,p->border,p->border);
    }
    if (rects) XFree(rects);
    Atom type;
    int bits;
    unsigned long n,left;
    unsigned char *data=NULL;
#ifdef LIVE_OUTPUT
    /* Clear client-defined holes after all drawing, including the corners. */
    if (p->shape) {
        XRectangle rect={0,0,p->width,p->height};
        p->cutout=XFixesCreateRegion(d,&rect,1);
        XFixesSubtractRegion(d,p->cutout,p->cutout,p->shape);
    }
#endif
    bool styled=false;
    if (XGetWindowProperty(d,p->window,s->frame_style,0,4,False,XA_CARDINAL,
            &type,&bits,&n,&left,&data)==Success && type==XA_CARDINAL && bits==32 &&
            (n==3 || n==4) && !left) {
        const unsigned long *v=(const unsigned long *)data;
        bool top=n==4 && v[3]==1;
        if ((n==3 || top) && v[0]<=48 && v[1]>=1 && v[1]<=4 &&
                p->width>2*(int)v[1] && p->height>(int)v[1]) {
            int r=v[0];
            if (r>p->width/2) r=p->width/2;
            if (r>p->height) r=p->height;
            if (full) p->opaque_radius=top ? -1 : r;
            p->outline=(XRenderColor){((v[2]>>16)&255)*257,((v[2]>>8)&255)*257,(v[2]&255)*257,65535};
            frame_regions(s,p,r,v[1],top);
            styled=true;
        }
    }
    if (!styled) release_corners(d,&p->corners);
    if (data) XFree(data);
}

#ifdef LIVE_OUTPUT
/* The proxy sets its random key before mapping. A reused XID alone must
 * never redirect a new window to the previous application's reader. */
static uint32_t direct_token(Layers *s, Window w) {
    Atom type;
    int bits;
    unsigned long count,left;
    unsigned char *data=NULL;
    uint32_t token=0;
    if (XGetWindowProperty(s->d,w,s->proxy_key,0,8,False,XA_STRING,
            &type,&bits,&count,&left,&data)==Success && type==XA_STRING && bits==8 &&
            count==32 && !left && data && strspn((char *)data,"0123456789abcdef")==32) {
        data[8]='\0';
        token=(uint32_t)w ^ (uint32_t)strtoul((char *)data,NULL,16);
    }
    if (data) XFree(data);
    return token;
}
#endif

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
    if (!p) { perror("xdesx-wm: allocating window layer"); exit(1); }
    p->window = w;
    p->generation = ++s->serial;
    if (!p->generation) p->generation = ++s->serial;
    p->version = 1;
    p->opaque = format->type == PictTypeDirect && !format->direct.alphaMask;
#ifdef LIVE_OUTPUT
    if (s->frame_for && a.override_redirect && p->opaque && !a.border_width) {
        Atom type;
        int bits;
        unsigned long n,left;
        unsigned char *data=NULL;
        if (XGetWindowProperty(s->d,w,s->frame_for,0,1,False,XA_WINDOW,
                &type,&bits,&n,&left,&data)==Success && type==XA_WINDOW &&
                bits==32 && n==1 && !left) p->frame_for=*(Window *)data;
        if (data) XFree(data);
    }
    if (s->proxy_key && p->opaque && !a.border_width) p->proxy=direct_token(s,w);
#endif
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
#ifdef LIVE_OUTPUT
    /* Keep the desktop plane together. A scaled Android layer for each tile
     * can push an otherwise static app between display pipes and the GPU
     * whenever the pointer moves. Never flatten across an application.
     * The optional unified GPU path already owns the entire stack. */
    bool desktop = !s->gpu;
#endif
    for (unsigned i=0; i<count; i++) {
        Layer **cur = &s->bottom;
        while (*cur && (*cur)->window != children[i]) cur = &(*cur)->next;
        if (!*cur) continue;
        Layer *p = *cur;
        *cur = p->next;
        Window below = i ? children[i-1] : None;
#ifdef LIVE_OUTPUT
        desktop = desktop && s->is_desktop(p->window);
        if (p->on_root != desktop || (desktop && p->below != below)) {
            p->on_root = desktop;
            p->deferred = false;
            if (s->independent) {
                dirty_rect(s,p->x,p->y,p->width,p->height);
                s->root_damage = true;
            }
        }
#endif
        p->below = below;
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
    s->backdrop = true;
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
#ifdef LIVE_OUTPUT
    if (s->gpu) {
        if (!s->background) {
            XRenderColor black={0,0,0,0xffff};
            s->background=XRenderCreateSolidFill(s->d,&black);
        }
        if (!(s->wallpaper_id=++s->serial)) s->wallpaper_id=++s->serial;
    }
#endif
    invalidate(s,0,0,s->width,s->height);
}

static void resize(Layers *s, int w, int h) {
    s->backdrop = true;
    if (s->canvas) XRenderFreePicture(s->d,s->canvas);
    Pixmap canvas = XCreatePixmap(s->d,s->root,w,h,s->format->depth);
    s->canvas = XRenderCreatePicture(s->d,canvas,s->format,0,NULL);
    XFreePixmap(s->d,canvas); /* the Picture retains it */
    s->width = w;
    s->height = h;
#ifdef LIVE_OUTPUT
    if (s->gpu && !(s->wallpaper_id=++s->serial)) s->wallpaper_id=++s->serial;
#endif
    invalidate(s,0,0,w,h);
}

/* Clip both the fallback and the desktop plane to Damage. Widget input
 * still goes to its original X window, even while Android owns the apps. */
static void paint_root(Layers *s) {
    Display *d = s->d;
    XFixesSetPictureClipRegion(d,s->canvas,0,0,s->dirty);
    XFixesSetPictureClipRegion(d,s->output,0,0,s->dirty);
    if (s->background) {
        XRenderComposite(d,PictOpSrc,s->background,None,s->canvas,0,0,0,0,0,0,s->width,s->height);
    } else {
        XRenderColor bg = {0,0,0,0xffff};
        XRenderFillRectangle(d,PictOpSrc,s->canvas,&bg,0,0,s->width,s->height);
    }
    for (Layer *p=s->bottom; p && (!s->independent || p->on_root); p=p->next) {
        if (p->shape) {
            XFixesCopyRegion(d,s->scratch,p->shape);
            XFixesTranslateRegion(d,s->scratch,p->x,p->y);
            XFixesIntersectRegion(d,s->scratch,s->scratch,s->dirty);
            XFixesSetPictureClipRegion(d,s->canvas,0,0,s->scratch);
        }
        XRenderComposite(d,PictOpOver,p->picture,None,s->canvas,0,0,0,0,p->x,p->y,p->width,p->height);
        if (p->edge) {
            XFixesCopyRegion(d,s->scratch,p->edge);
            XFixesTranslateRegion(d,s->scratch,p->x,p->y);
            XFixesIntersectRegion(d,s->scratch,s->scratch,s->dirty);
            XFixesSetPictureClipRegion(d,s->canvas,0,0,s->scratch);
            XRenderFillRectangle(d,PictOpSrc,s->canvas,&p->outline,p->x,p->y,p->width,p->height);
        }
        if (p->arcs) {
            XFixesCopyRegion(d,s->scratch,p->arcs);
            XFixesTranslateRegion(d,s->scratch,p->x,p->y);
            XFixesIntersectRegion(d,s->scratch,s->scratch,s->dirty);
            XFixesSetPictureClipRegion(d,s->canvas,0,0,s->scratch);
            paint_corners(d,&p->corners,p->picture,s->canvas,PictOpOver,p->x,p->y,p->width,p->height);
        }
        if (p->shape) XFixesSetPictureClipRegion(d,s->canvas,0,0,s->dirty);
    }
    XRenderComposite(d,PictOpSrc,s->canvas,None,s->output,0,0,0,0,0,0,s->width,s->height);
    XFixesSetRegion(d,s->dirty,NULL,0);
    s->backdrop = s->root_damage = false;
    XFlush(d);
}

#ifdef LIVE_OUTPUT
/* Session-local status, also used by the panel to request a manual retry. */
enum { OUTPUT_RENDER, OUTPUT_CONNECTING, OUTPUT_ANDROID, OUTPUT_FALLBACK };

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000 + t.tv_nsec/1000000;
}

static void status(Layers *s, unsigned long mode) {
    XChangeProperty(s->d,s->root,s->status,XA_CARDINAL,32,PropModeReplace,
                    (unsigned char *)&mode,1);
    XFlush(s->d);
}

#ifdef __ANDROID__
/* Only an explicit return to a repainted root permits single-surface capture.
 * If the menu is busy, leave capture disabled. Never wait for an answer. */
static void confirm_render(void) {
    const char *name=getenv("XDESK_MENU");
    struct sockaddr_un addr={.sun_family=AF_UNIX};
    if (!name || !*name || strlen(name)>=sizeof(addr.sun_path)) return;
    size_t n=strlen(name);
    memcpy(addr.sun_path+1,name,n);
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if (fd<0) return;
    struct ucred peer;
    socklen_t len=sizeof(peer);
    static const char message[]="wm-rendered-v1\n";
    if (!connect(fd,(struct sockaddr *)&addr,offsetof(struct sockaddr_un,sun_path)+1+n) &&
        !getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&peer,&len) && len==sizeof(peer) && peer.uid==getuid())
        (void)send(fd,message,sizeof(message)-1,MSG_NOSIGNAL);
    close(fd);
}
#endif

static void fallback(Layers *s, bool failed) {
    /* Never try to reconstruct a desktop from the set of damaged regions
     * accumulated while the compositor was absent. Repaint it once. */
    bool repaint = s->independent;
    if (repaint) {
        s->independent = false;
        invalidate(s,0,0,s->width,s->height);
        paint_root(s);
    }
    if (s->live) {
        live_close(s->live);
        for (Layer *p=s->bottom; p; p=p->next) live_reset_damage(s->d,&p->history);
    }
    s->live = NULL;
    s->retry_at = 0;
    s->retries = 0;
    s->blocked_bytes = 0;
    s->requested = failed;
    status(s,failed ? OUTPUT_FALLBACK : OUTPUT_RENDER);
#ifdef __ANDROID__
    if (!failed && repaint) confirm_render();
#endif
}

static void connect_output(Layers *s) {
    s->retry_at = 0;
    s->blocked_bytes = 0;
    s->live = live_open(s->d);
    if (!s->live) { fallback(s,true); return; }
    s->changed = true;
    status(s,OUTPUT_CONNECTING);
}

/* Fully covered RGB windows need no buffer. Never infer opacity from an
 * ARGB visual or a bounding shape. Re-entry always starts from a fresh copy. */
static bool visible(const Layers *s, const Layer *p) {
    int left = p->x > 0 ? p->x : 0, top = p->y > 0 ? p->y : 0;
    int right = p->x+p->width, bottom = p->y+p->height;
    if (right > s->width) right = s->width;
    if (bottom > s->height) bottom = s->height;
    if (left>=right || top>=bottom) return false;
    for (const Layer *q=p->next; q; q=q->next) {
        int r=q->opaque_radius;
        if (!q->opaque || r<0 || q->x>left || q->y>top ||
                q->x+q->width<right || q->y+q->height<bottom) continue;
        /* The full-width upper band and the full-height central strip are
         * opaque even with WM-rounded bottom corners. */
        if (bottom<=q->y+q->height-r || (left>=q->x+r && right<=q->x+q->width-r))
            return false;
    }
    return true;
}

/* An RGB pixmap that fills its rectangle. Rounded corners and shapes leave
 * transparent pixels in the copy. */
static bool solid(const Layer *p) {
    return p->opaque && !p->opaque_radius;
}

/* The preflight avoids opening an Android lease when it is already clear
 * that the complete stack cannot fit. Allocation also checks row padding. */
static Layer *paired_title(const Layers *s, Layer *p) {
    Layer *t=p->next;
    /* Never flatten an intervening popup or a client eligible for direct
     * submission. The X input windows and their hit areas stay unchanged. */
    if (!t || t->frame_for!=p->window || p->border || p->cutout || t->cutout ||
        (p->proxy && !p->edge) || t->x!=p->x || t->width!=p->width ||
        t->y+t->height!=p->y || t->height+p->height>LIVE_LIMIT ||
        !visible(s,t)) return NULL;
    return t;
}

static int stack_sources(Layers *s, LiveSource *items, uint64_t *bytes) {
    int n = 0;
    *bytes = 0;
    if (s->gpu) {
        /* Reserve the backdrop and all final output slots. A stable
         * generation keeps the wallpaper out of the steady-state copy path. */
        *bytes=(uint64_t)s->width*s->height*4*(LIVE_SLOTS+GPU_OUTPUT_SLOTS);
        if (!s->background || !s->wallpaper_id || *bytes>LIVE_BYTES) return -1;
        if (items) items[0]=(LiveSource){.id=s->wallpaper_id,.version=1,
            .picture=s->background,.width=s->width,.height=s->height};
        ++n;
    }
    for (Layer *p=s->bottom; p; p=p->next) {
        if (p->on_root || !visible(s,p)) {
            if (items) live_reset_damage(s->d,&p->history);
            continue;
        }
        Layer *t=s->frame_for ? paired_title(s,p) : NULL;
        int height=p->height+(t ? t->height : 0);
        *bytes += (uint64_t)p->width * height * 4 * LIVE_SLOTS;
        if (n==LIVE_MAX || *bytes>LIVE_BYTES || p->width>LIVE_LIMIT || height>LIVE_LIMIT)
            return -1;
        if (items) {
            LiveSource *src=&items[n];
            *src=(LiveSource){.id=p->generation,.version=p->version,
                .xid=!p->cutout && !p->edge ? p->proxy : 0,
                .damage=s->partial ? &p->history : NULL,
                .picture=p->picture,.cutout=p->cutout,.edge=p->edge,.outline=p->outline,.corners=p->corners,
                .x=p->x,.y=t ? t->y : p->y,.width=p->width,.height=height,
                .opaque=solid(p) && (!t || solid(t))};
            if (t) {
                if (p->paired_title!=t->generation) {
                    p->paired_title=t->generation;
                    if (!(p->pair_id=++s->serial)) p->pair_id=++s->serial;
                }
                src->id=p->pair_id;
                src->title=(LiveTitle){.picture=t->picture,.edge=t->edge,.outline=t->outline,
                    .corners=t->corners,.version=t->version,.height=t->height};
                live_reset_damage(s->d,&t->history);
            }
        }
        if (t) p=t;
        ++n;
    }
    return n;
}

/* A byte ceiling of UINT64_MAX means the stack simply exceeded a hard
 * limit. Under memory pressure wait for a smaller stack or a new output.
 * Neither damage nor a failed handshake wakes an idle fallback desktop. */
static void trim_output(Layers *s, uint64_t ceiling) {
    fallback(s,true);
    s->blocked_bytes = ceiling ? ceiling : 1;
    s->layout_changed = false;
}

static void output_ready(Layers *s, int delay) {
    if (!s->requested || s->live) return;
    uint64_t bytes;
    if (stack_sources(s,NULL,&bytes)<0) {
        trim_output(s,UINT64_MAX);
        return;
    }
    s->blocked_bytes = 0;
    s->retries = 1; /* the old lease may still be waiting on its last fence */
    if (delay) s->retry_at = now_ms()+delay;
    else connect_output(s);
}

static void service_output(Layers *s) {
    if (s->blocked_bytes && s->layout_changed) {
        uint64_t bytes;
        bool fits = stack_sources(s,NULL,&bytes)>=0 && bytes<s->blocked_bytes;
        s->retry_at = fits ? now_ms()+300 : 0;
        if (fits) s->retries = 1;
    }
    s->layout_changed = false;
    if (s->retry_at && now_ms()>=s->retry_at) {
        uint64_t bytes;
        if (stack_sources(s,NULL,&bytes)<0) trim_output(s,UINT64_MAX);
        else connect_output(s);
    }
    if (!s->live) return;
    if (s->pending) s->changed = true;
    enum LiveState state = live_poll(s->live);
    if (state==LIVE_FAILED) {
        /* Bound handshake races. After a successful handoff only a new
         * Surface/layout notification or the user may request a new lease. */
        if (!s->independent && s->retries) {
            live_close(s->live);
            s->live = NULL;
            s->retry_at = now_ms() + (s->retries-- == 2 ? 600 : 1800);
        } else fallback(s,true);
        return;
    }
    if (state==LIVE_CONNECTING || state==LIVE_PENDING) return;
    if (state==LIVE_PRESENTED && !s->independent) {
        s->independent = true;
        s->backdrop = true;
        s->retries = 0;
        status(s,OUTPUT_ANDROID);
    }
    if (s->changed) {
        s->changed = false;
        LiveSource items[LIVE_MAX];
        uint64_t bytes;
        int n = stack_sources(s,items,&bytes);
        if (n<0) trim_output(s,UINT64_MAX);
        else if (!live_send(s->live,s->width,s->height,items,n)) {
            if (live_limited(s->live)) trim_output(s,bytes);
            else fallback(s,true);
        }
    }
}
#endif

void layers_present(Layers *s) {
    if (s->reorder) order(s);
#ifdef LIVE_OUTPUT
    if (s->independent && s->layout_changed) {
        for (Layer *p=s->bottom; p && p->on_root; p=p->next) {
            if (p->deferred && visible(s,p)) {
                p->deferred = false;
                dirty_rect(s,p->x,p->y,p->width,p->height);
                s->root_damage = true;
            }
        }
    }
    service_output(s);
#endif
    if (s->independent && s->backdrop) {
        XRectangle all = {0,0,s->width,s->height};
        XFixesSetRegion(s->d,s->dirty,&all,1);
        paint_root(s);
    } else if (s->root_damage || (s->pending && !s->independent)) paint_root(s);
    s->pending = false;
    XFlush(s->d);
}

/* Wake on a release or a disconnect even when there are no X events. */
void layers_wait(Layers *s) {
#ifdef LIVE_OUTPUT
    while ((s->live || s->retry_at) && !XPending(s->d)) {
        int64_t delay = s->retry_at ? s->retry_at-now_ms() : -1;
        if (s->retry_at && delay<0) delay=0;
        struct pollfd fds[] = {{ConnectionNumber(s->d),POLLIN,0},
                               {s->live ? live_fd(s->live) : -1,POLLIN,0}};
        unsigned left = alarm(0);
        int n = poll(fds,2,(int)delay);
        alarm(left);
        if (n<0) continue;
        /* Fold damage already waiting on X into the next available credit.
         * The event loop still forces a submission after 64 queued events. */
        if (s->prefer_damage && fds[1].revents && (fds[0].revents & POLLIN) && XPending(s->d)) break;
        if (!n || fds[1].revents) layers_present(s);
        if (fds[0].revents && XPending(s->d)) break;
    }
#else
    (void)s;
#endif
}

Layers *layers_event(Layers *s, XEvent *e) {
#ifdef LIVE_OUTPUT
    if (e->type==ClientMessage && e->xclient.window==s->root &&
        e->xclient.message_type==s->status && e->xclient.format==32) {
        long action = e->xclient.data.l[0];
        if (action==0) fallback(s,false);
        else if (action==1) {
            s->requested = true;
            output_ready(s,0);
        } else if (action==2) {
            /* A notification may be queued alongside the previous EOF. */
            if (s->live && live_poll(s->live)==LIVE_FAILED) fallback(s,true);
            output_ready(s,0);
        } else if (action==3 && s->requested) {
            uint64_t bytes;
            int n = stack_sources(s,NULL,&bytes);
            trim_output(s,n<0 ? UINT64_MAX : bytes);
        }
        return s;
    }
#endif
    if (e->xany.send_event) return s;
    if (e->type == SelectionClear && e->xselectionclear.selection == s->selection) {
        /* Only the preview relinquishes ownership. Keep the X session,
         * window policy, and app connections alive. */
#ifdef LIVE_OUTPUT
        if (s->live) live_close(s->live);
        XDeleteProperty(s->d,s->root,s->status);
#endif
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
            ++p->version;
            footprint(s,p);
        }
        return s;
    }
    if (e->type == s->damage_event + XDamageNotify) {
        XDamageNotifyEvent *change = (XDamageNotifyEvent *)e;
        for (Layer *p=s->bottom; p; p=p->next) {
            if (p->damage != change->damage || p->pixmap != change->drawable) continue;
            ++p->version;
            bool collect=false;
#ifdef LIVE_OUTPUT
            /* A fully covered widget can update often. Defer the root swap
             * until exposed, then draw the latest pixmap exactly once. */
            if (s->independent && p->on_root && !s->reorder && !visible(s,p)) {
                XDamageSubtract(s->d,p->damage,None,None);
                p->deferred = true;
                break;
            }
            /* The first stack may have been submitted before its ACK.
             * Preserve those changes for both the overlay and live slots. */
            collect=s->partial && s->live && (p->history.stale[0] || p->history.stale[1]);
#endif
            bool root = !s->independent || p->on_root;
            XDamageSubtract(s->d,p->damage,None,collect || root ? s->scratch : None);
#ifdef LIVE_OUTPUT
            if (collect) live_accumulate_damage(s->d,&p->history,s->scratch);
#endif
            if (root) {
                XFixesTranslateRegion(s->d,s->scratch,p->x,p->y);
                XFixesUnionRegion(s->d,s->dirty,s->dirty,s->scratch);
            }
            if (s->independent && p->on_root) s->root_damage = true;
            else s->pending = true;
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
            if (s->width == q->width && s->height == q->height) break;
#ifdef LIVE_OUTPUT
            if (s->live) fallback(s,true);
#endif
            resize(s,q->width,q->height);
#ifdef LIVE_OUTPUT
            output_ready(s,350);
#endif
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
#ifdef LIVE_OUTPUT
        s->layout_changed = true;
#endif
        invalidate(s,0,0,s->width,s->height);
        break;
    case PropertyNotify:
        if (e->xproperty.window==s->root && e->xproperty.atom==s->wallpaper) wallpaper(s);
        if (e->xproperty.atom==s->frame_style) {
            Layer *p=lookup(s,e->xproperty.window);
            if (p) {
                read_shape(s,p);
                ++p->version;
                footprint(s,p);
            }
        }
        break;
    case Expose:
        if (e->xexpose.window==s->overlay) {
            s->backdrop = true;
            invalidate(s,e->xexpose.x,e->xexpose.y,e->xexpose.width,e->xexpose.height);
        }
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

Layers *layers_start(Display *display, Window owner, bool (*is_desktop)(Window)) {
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
    s->is_desktop = is_desktop;
    s->root = root;
    s->damage_event = damage;
    s->shape_event = shape;
    s->selection = selection;
    s->frame_style = XInternAtom(display,"_XDESX_FRAME_STYLE",False);
#ifdef LIVE_OUTPUT
    const char *adapt=getenv("XDESX_WM_ADAPT");
    s->prefer_damage = adapt && !strcmp(adapt,"1");
    const char *gpu=getenv("XDESX_WM_GPU");
    s->gpu=gpu && !strcmp(gpu,"1");
    const char *compact=getenv("XDESX_WM_COMPACT");
    if (compact && !strcmp(compact,"1")) s->frame_for=XInternAtom(display,"_XDESX_FRAME_FOR",False);
    const char *damage_mode=getenv("XDESX_WM_DAMAGE");
    const char *direct_mode=getenv("XDESX_WM_DIRECT");
    s->partial=damage_mode && !strcmp(damage_mode,"1");
    if (direct_mode && !strcmp(direct_mode,"1")) s->proxy_key=XInternAtom(display,"_XDESX_KEY",False);
#endif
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
#ifdef LIVE_OUTPUT
    s->status = XInternAtom(display,"_XDESX_LIVE_STATE",False);
    /* Keep the same compositor and decorations in the XRender control.
     * A plain WM without --layers has no compositor at all. */
    const char *trial = getenv("XDESX_WM_TRIAL");
    if (trial && !strcmp(trial,"render")) {
        status(s,OUTPUT_RENDER);
    } else {
        s->requested = true;
        s->retries = 2;
        s->retry_at = now_ms()+700;
        status(s,OUTPUT_CONNECTING);
    }
#endif
    return s;
}
