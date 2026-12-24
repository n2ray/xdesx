/* Sizing on the client grid matters for terminal cells and aspect-locked
 * Android proxies. The title occupies work area outside the client. */
static int dimension(int value, int min, int max, int base, int inc) {
    if (min < 1 || min > 65535) min = 1;
    if (max < min || max > 65535) max = 65535;
    if (base < 0 || base > max) base = 0;
    if (value > max) value = max;
    if (inc > 1 && value > base) value -= (value-base)%inc;
    return value < min ? min : value;
}

static void constrain_size(Rect *r, XSizeHints *h, bool vertical) {
    if ((h->flags & PAspect) && h->min_aspect.x>0 && h->min_aspect.y>0 &&
            h->max_aspect.x>0 && h->max_aspect.y>0) {
        double lo=(double)h->min_aspect.x/h->min_aspect.y;
        double hi=(double)h->max_aspect.x/h->max_aspect.y;
        double ratio=(double)r->w/r->h;
        if (ratio<lo || ratio>hi) {
            double wanted=ratio<lo?lo:hi;
            double width=r->h*wanted, height=r->w/wanted;
            if ((vertical && width<=65535) || height>65535) r->w=(int)(width+.5);
            else r->h=(int)(height+.5);
        }
    }
    r->w=dimension(r->w,h->flags & PMinSize ? h->min_width : 1,
            h->flags & PMaxSize ? h->max_width : 65535,
            h->flags & PBaseSize ? h->base_width : (h->flags & PMinSize ? h->min_width : 0),
            h->flags & PResizeInc ? h->width_inc : 1);
    r->h=dimension(r->h,h->flags & PMinSize ? h->min_height : 1,
            h->flags & PMaxSize ? h->max_height : 65535,
            h->flags & PBaseSize ? h->base_height : (h->flags & PMinSize ? h->min_height : 0),
            h->flags & PResizeInc ? h->height_inc : 1);
}

static XSizeHints size_hints(Window w) {
    XSizeHints hints={0};
    long supplied;
    if (!XGetWMNormalHints(display,w,&hints,&supplied)) hints.flags=0;
    return hints;
}

static Rect available(Client *c) {
    Rect work=desk.work;
    int title=c->title<work.h ? c->title : 0;
    work.y+=title;
    work.h-=title;
    return work;
}

/* On drag, permit a partially off-screen client, but always leave a reachable
 * portion of the title. On map and on output changes, fit the whole window. */
static void keep_reachable(Rect *r, Rect work, bool fit) {
    int grip=r->w<64 ? r->w : 64;
    if (grip>work.w) grip=work.w;
    int minx=fit ? work.x : work.x+grip-r->w;
    int maxx=work.x+work.w-(fit ? r->w : grip);
    int maxy=work.y+work.h-(fit ? r->h : 1);
    if (r->x>maxx) r->x=maxx;
    if (r->y>maxy) r->y=maxy;
    if (r->x<minx) r->x=minx;
    if (r->y<work.y) r->y=work.y;
}

/* A window taller than the work area may go up until its lower edge shows. */
static void keep_moved(Rect *r, Rect work) {
    if (r->h>work.h) {
        work.y-=r->h-work.h;
        work.h=r->h;
    }
    keep_reachable(r,work,false);
}

static void fit_client(Client *c, bool center) {
    if (c->role!=APP) return;
    Rect *r=&c->normal, work=available(c);
    Client *parent=center ? resolve(&desk,c->parent) : NULL;
    if (r->w>work.w || r->h>work.h || parent) {
        XSizeHints hints=size_hints(c->key.xid);
        if (r->w>work.w || r->h>work.h) {
            if (r->w>work.w && (!c->keep_requested_width || (hints.flags & PMinSize)))
                r->w=work.w;
            if (r->h>work.h) r->h=work.h;
            bool vertical=(hints.flags & PAspect) &&
                (int64_t)r->w*hints.max_aspect.y>(int64_t)r->h*hints.max_aspect.x;
            /* Below its minimum size a program cuts off its own controls. Let
             * it reach past the work area instead, where it can be moved. */
            constrain_size(r,&hints,vertical);
        }
        if (parent && !(hints.flags & (USPosition|PPosition))) {
            Rect owner=geometry(&desk,parent);
            r->x=owner.x+(owner.w-r->w)/2;
            r->y=owner.y+(owner.h-r->h)/2;
        }
    }
    keep_reachable(r,work,true);
}
