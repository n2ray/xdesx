/* A real redirected X11 stack with a controllable presentation callback.
 * Inspect the actual root on either side of the ACK, not just WM metadata. */
#define _POSIX_C_SOURCE 200809L
#include "layers.h"
#include "live-output.h"
#include "live-protocol.h"
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <assert.h>
#include <X11/extensions/shape.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct LiveOutput { enum LiveState state; };
static struct LiveOutput output;
static LiveSource sent[LIVE_MAX];
static int count, batches, opens;
static bool limited;
static Display *d;
static Window root, tile, tile2;
static bool desktop_window(Window w) { return w==tile || w==tile2; }
static Layers *layers;

LiveOutput *live_open(Display *display) {
    assert(display==d);
    ++opens;
    output.state=LIVE_READY_TO_SEND;
    return &output;
}
int live_fd(LiveOutput *out) { (void)out; return -1; }
enum LiveState live_poll(LiveOutput *out) { return out->state; }
bool live_limited(const LiveOutput *out) { (void)out; return limited; }
void live_close(LiveOutput *out) { out->state=LIVE_FAILED; }
bool live_send(LiveOutput *out,int w,int h,const LiveSource *items,int n) {
    assert(w==1280 && h==720 && n>=0 && n<=LIVE_MAX);
    assert(out->state==LIVE_READY_TO_SEND || out->state==LIVE_PRESENTED);
    if (limited) return false;
    memcpy(sent,items,n*sizeof(*sent));
    count=n;
    ++batches;
    out->state=LIVE_PENDING;
    return true;
}

static void drain(void) {
    for (int i=0; i<10; i++) {
        XSync(d,False);
        if (!XPending(d)) break;
        while (XPending(d)) {
            XEvent e;
            XNextEvent(d,&e);
            layers=layers_event(layers,&e);
            assert(layers);
        }
        layers_present(layers);
    }
}

static void acknowledge(void);

static void check_slot(Pixmap pm, Picture target, Pixmap reference, Picture full,
                       unsigned slot, bool fresh, int64_t expected) {
    assert(count==1 && output.state==LIVE_PENDING && sent[0].damage && sent[0].opaque==!sent[0].edge);
    LiveCopy copy=live_copy_slot(d,target,&sent[0],slot,fresh,true);
    assert(copy.clipped==(expected!=250*140));
    assert(copy.pixels==expected);
    live_copy_picture(d,full,&sent[0],None);
    XImage *a=XGetImage(d,pm,0,0,250,140,AllPlanes,ZPixmap);
    XImage *b=XGetImage(d,reference,0,0,250,140,AllPlanes,ZPixmap);
    assert(a && b && a->bytes_per_line==b->bytes_per_line);
    assert(!memcmp(a->data,b->data,(size_t)a->height*a->bytes_per_line));
    XDestroyImage(a);
    XDestroyImage(b);
}

/* Damage on one side must survive a swap on the other. Compare each slot
 * to an unclipped copy, including changes while awaiting a previous ACK. */
static void check_damage(Window w) {
    Pixmap pm[3];
    Picture pic[3];
    for (int i=0; i<3; ++i) {
        pm[i]=XCreatePixmap(d,root,250,140,32);
        pic[i]=XRenderCreatePicture(d,pm[i],XRenderFindStandardFormat(d,PictStandardARGB32),0,NULL);
    }
    GC gc=XCreateGC(d,w,0,NULL);
    check_slot(pm[0],pic[0],pm[2],pic[2],0,true,250*140);
    /* A paint during the first handoff still belongs in slot zero's history. */
    XSetForeground(d,gc,0x123456);
    XFillRectangle(d,w,gc,10,20,7,5);
    drain();
    acknowledge();
    check_slot(pm[1],pic[1],pm[2],pic[2],1,false,250*140);
    acknowledge();
    XFillRectangle(d,w,gc,170,70,9,5);
    drain();
    check_slot(pm[0],pic[0],pm[2],pic[2],0,false,(7+9)*5);
    int before=batches;
    for (int i=0; i<3; ++i) {
        XSetForeground(d,gc,0x010101*(i+1));
        XFillRectangle(d,w,gc,30+20*i,80,10,5);
        drain();
    }
    assert(batches==before);
    acknowledge();
    check_slot(pm[1],pic[1],pm[2],pic[2],1,false,(9+30)*5);
    acknowledge();
    for (int i=0; i<8; ++i) {
        XSetForeground(d,gc,0x010101*(i+4));
        XFillRectangle(d,w,gc,i%2 ? 10 : 175,40,4,4);
        drain();
        check_slot(pm[i%2],pic[i%2],pm[2],pic[2],i%2,false,i ? 32 : 30*5+16);
        if (i<7) acknowledge();
    }
    for (int i=0; i<18; ++i) {
        XFillRectangle(d,w,gc,10+i,10,1,1);
        drain();
    }
    acknowledge();
    check_slot(pm[0],pic[0],pm[2],pic[2],0,false,250*140);
    acknowledge();
    XClearWindow(d,w);
    drain();
    check_slot(pm[1],pic[1],pm[2],pic[2],1,false,250*140);
    acknowledge();
    for (int i=0; i<3; ++i) {
        XRenderFreePicture(d,pic[i]);
        XFreePixmap(d,pm[i]);
    }
    XFreeGC(d,gc);
    puts("PASS live damage: alternating slots, deferred ACKs, full-reference pixels and stall reset");
}
/* Exercise the exact copy operation used for Android hardware buffers. */
static void check_corner_pixels(Window w, Window back) {
    Atom style=XInternAtom(d,"_XDESX_FRAME_STYLE",False);
    XSelectInput(d,w,PropertyChangeMask);
    unsigned long v[]={12,2,0x987654};
    XChangeProperty(d,w,style,XA_CARDINAL,32,PropModeReplace,(unsigned char *)v,3);
    drain();
    assert(count==1 && sent[0].edge && sent[0].corners.mask && !sent[0].cutout && !sent[0].xid && !sent[0].opaque);
    assert(!sent[0].damage->stale[0] && !sent[0].damage->stale[1]);
    Pixmap pm=XCreatePixmap(d,root,250,140,32);
    Picture target=XRenderCreatePicture(d,pm,XRenderFindStandardFormat(d,PictStandardARGB32),0,NULL);
    LiveCopy first=live_copy_slot(d,target,&sent[0],0,false,true);
    assert(!first.clipped && first.pixels==250*140);
    XImage *img=XGetImage(d,pm,0,0,250,140,AllPlanes,ZPixmap);
    assert(img && XGetPixel(img,0,139)==0 && XGetPixel(img,249,139)==0);
    unsigned long half=XGetPixel(img,8,139);
    assert(half==XGetPixel(img,241,139));
    assert((half>>24)>=120 && (half>>24)<=128);
    assert(((half>>16)&255)>=72 && ((half>>16)&255)<=76);
    assert(XGetPixel(img,0,0)==0xff987654 && XGetPixel(img,249,79)==0xff987654);
    assert(XGetPixel(img,4,0)==0xff00ff00 && XGetPixel(img,111,138)==0xff987654);
    XDestroyImage(img);
    acknowledge();
    Pixmap ref=XCreatePixmap(d,root,250,140,32);
    Picture full=XRenderCreatePicture(d,ref,XRenderFindStandardFormat(d,PictStandardARGB32),0,NULL);
    GC gc=XCreateGC(d,w,0,NULL);
    XSetForeground(d,gc,0x423921);
    XFillRectangle(d,w,gc,0,126,14,14);
    drain();
    check_slot(pm,target,ref,full,0,false,14*14);
    acknowledge();
    XClearArea(d,w,0,126,14,14,False);
    drain();
    check_slot(pm,target,ref,full,0,false,14*14);
    acknowledge();
    XFreeGC(d,gc);
    XRenderFreePicture(d,full);
    XFreePixmap(d,ref);
    /* Move the lower surface under a transparent bottom corner, then
     * return it to the opaque band and introduce a client-shaped hole. */
    XMoveWindow(d,back,80,120);
    drain();
    assert(count==2);
    output.state=LIVE_PRESENTED;
    XMoveWindow(d,back,100,100);
    drain();
    assert(count==1);
    output.state=LIVE_PRESENTED;
    XRectangle hole={0,122,20,18};
    XShapeCombineRectangles(d,w,ShapeBounding,0,0,&hole,1,ShapeSubtract,Unsorted);
    drain();
    assert(count==2 && sent[1].cutout && !sent[1].xid && !sent[0].xid);
    live_copy_picture(d,target,&sent[1],None);
    img=XGetImage(d,pm,0,0,250,140,AllPlanes,ZPixmap);
    assert(img && XGetPixel(img,8,139)==0 && XGetPixel(img,18,123)==0);
    assert(XGetPixel(img,241,139)==half);
    XDestroyImage(img);
    output.state=LIVE_PRESENTED;
    XShapeCombineMask(d,w,ShapeBounding,0,0,None,ShapeSet);
    drain();
    assert(count==1);
    output.state=LIVE_PRESENTED;
    XDeleteProperty(d,w,style);
    drain();
    assert(count==1 && !sent[0].edge && !sent[0].cutout && !sent[0].corners.mask);
    assert(sent[0].xid==((uint32_t)w ^ 0xabcdef10u));
    live_copy_picture(d,target,&sent[0],None);
    img=XGetImage(d,pm,0,0,250,140,AllPlanes,ZPixmap);
    assert(img && XGetPixel(img,0,139)==0xff00ff00 && XGetPixel(img,0,0)==0xff00ff00);
    XDestroyImage(img);
    XRenderFreePicture(d,target);
    XFreePixmap(d,pm);
    puts("PASS live ARGB corner alpha, edge colour, clip reset and occlusion");
}

static void acknowledge(void) {
    assert(output.state==LIVE_PENDING);
    output.state=LIVE_PRESENTED;
    layers_present(layers);
    drain();
}
/* Stock Xvfb emits Damage even for compCopyWindow's no-copy branch.
 * Replay the configure-only events from the patched Android server here.
 * Also use an actual Xvfb move + repaint below so real damage is preserved. */
static void geometry_only(Window window, int x) {
    XEvent event={.xconfigure={.type=ConfigureNotify,.window=window,
        .x=x,.y=80,.width=250,.height=140}};
    layers_event(layers,&event);
    layers_present(layers);
}

/* Compare a compacted slot with two separately painted bands. The client
 * keeps its own damage coordinates, even though its first row is now 30. */
static void pair_slot(Pixmap pm, Picture target, LiveVersions *stored, unsigned slot,
                      bool fresh, bool clipped, int64_t area) {
    LiveSource *p=&sent[0];
    assert(count==1 && output.state==LIVE_PENDING && p->damage && !p->xid);
    assert(p->width==250 && p->height==170 && p->title.height==30);
    assert(p->edge && p->title.edge && p->corners.mask && p->title.corners.mask);
    LiveCopy work=live_update_slot(d,target,p,slot,fresh,true,stored);
    assert(work.clipped==clipped && work.pixels==area);
    assert(stored->body==p->version && stored->title==p->title.version);
    Pixmap ref=XCreatePixmap(d,root,250,170,32);
    Picture full=XRenderCreatePicture(d,ref,XRenderFindStandardFormat(d,PictStandardARGB32),0,NULL);
    live_copy_band(d,full,p->title.picture,None,p->title.edge,&p->title.outline,
                   &p->title.corners,0,250,30);
    live_copy_band(d,full,p->picture,None,p->edge,&p->outline,&p->corners,30,250,140);
    XImage *a=XGetImage(d,pm,0,0,250,170,AllPlanes,ZPixmap);
    XImage *b=XGetImage(d,ref,0,0,250,170,AllPlanes,ZPixmap);
    assert(a && b && a->bytes_per_line==b->bytes_per_line);
    assert(!memcmp(a->data,b->data,(size_t)a->height*a->bytes_per_line));
    assert(XGetPixel(a,0,0)==0 && XGetPixel(a,249,169)==0);
    assert(XGetPixel(a,0,29)==0xff906543 && XGetPixel(a,0,30)==0xff906543);
    assert(XGetPixel(a,115,29)==0xff643821 && XGetPixel(a,115,30)==0xff315579);
    XDestroyImage(a);
    XDestroyImage(b);
    XRenderFreePicture(d,full);
    XFreePixmap(d,ref);
}

static void check_paired_title(void) {
    Window body=XCreateSimpleWindow(d,root,80,80,250,140,0,0,0x315579);
    Window title=XCreateSimpleWindow(d,root,80,50,250,30,0,0,0x643821);
    XSetWindowAttributes attr={.override_redirect=True};
    XChangeWindowAttributes(d,title,CWOverrideRedirect,&attr);
    XSelectInput(d,body,PropertyChangeMask);
    Atom style=XInternAtom(d,"_XDESX_FRAME_STYLE",False);
    unsigned long v[]={12,2,0x906543,1};
    XChangeProperty(d,body,style,XA_CARDINAL,32,PropModeReplace,(unsigned char *)v,3);
    XChangeProperty(d,title,style,XA_CARDINAL,32,PropModeReplace,(unsigned char *)v,4);
    XChangeProperty(d,title,XInternAtom(d,"_XDESX_FRAME_FOR",False),XA_WINDOW,32,
                    PropModeReplace,(unsigned char *)&body,1);
    XChangeProperty(d,body,XInternAtom(d,"_XDESX_KEY",False),XA_STRING,8,PropModeReplace,
                    (unsigned char *)"abcdef10000000000000000000000000",32);
    XMapWindow(d,body);
    XMapWindow(d,title);
    drain();
    assert(count==1 && sent[0].x==80 && sent[0].y==50 && sent[0].title.height==30);
    uint32_t pair=sent[0].id;
    /* Drain initial Damage notifications before testing local updates. */
    for (int i=0;i<4 && output.state==LIVE_PENDING;++i) acknowledge();
    assert(output.state==LIVE_PRESENTED);
    Pixmap pm[2];
    Picture pic[2];
    LiveVersions stored[2]={{0}};
    for (int i=0;i<2;++i) {
        pm[i]=XCreatePixmap(d,root,250,170,32);
        pic[i]=XRenderCreatePicture(d,pm[i],XRenderFindStandardFormat(d,PictStandardARGB32),0,NULL);
    }
    GC gc=XCreateGC(d,body,0,NULL);
    XClearWindow(d,body);
    drain();
    pair_slot(pm[0],pic[0],&stored[0],0,true,false,250*170);
    acknowledge();
    XSetForeground(d,gc,0x431143);
    XFillRectangle(d,title,gc,30,8,7,5);
    drain();
    assert(sent[0].id==pair && sent[0].version==stored[0].body &&
           sent[0].title.version!=stored[0].title);
    pair_slot(pm[1],pic[1],&stored[1],1,false,false,250*170);
    acknowledge();
    XFillRectangle(d,body,gc,20,10,7,5);
    drain();
    /* Slot zero needs the previous title update as well as today's damage. */
    pair_slot(pm[0],pic[0],&stored[0],0,false,true,250*30+35);
    int prior=batches;
    XSetForeground(d,gc,0x2488ac);
    XFillRectangle(d,body,gc,150,80,9,5);
    drain();
    assert(batches==prior);
    acknowledge();
    pair_slot(pm[1],pic[1],&stored[1],1,false,true,35+45);
    acknowledge();
    XFillRectangle(d,title,gc,100,10,4,5);
    drain();
    pair_slot(pm[0],pic[0],&stored[0],0,false,true,250*30+45);
    acknowledge();
    XFillRectangle(d,title,gc,160,20,5,4);
    drain();
    pair_slot(pm[1],pic[1],&stored[1],1,false,false,250*30);
    acknowledge();

    XEvent pos={.xconfigure={.type=ConfigureNotify,.window=body,
        .x=85,.y=80,.width=250,.height=140}};
    layers_event(layers,&pos);
    pos.xconfigure.window=title;
    pos.xconfigure.y=50;
    pos.xconfigure.height=30;
    layers_event(layers,&pos);
    layers_present(layers);
    assert(sent[0].id==pair && sent[0].x==85);
    pair_slot(pm[1],pic[1],&stored[1],1,false,false,0);
    acknowledge();

    /* Direct Android content must regain its own layer. A fresh body slot
     * has no title offset, even though the previous shared slot did. */
    XDeleteProperty(d,body,style);
    drain();
    assert(count==2 && sent[0].id!=pair && sent[1].id!=pair);
    assert(sent[0].xid==((uint32_t)body^0xabcdef10u) && !sent[0].title.height);
    assert(sent[0].height==140 && sent[0].y==80 && sent[1].height==30 && sent[1].y==50);
    LiveCopy split=live_update_slot(d,pic[0],&sent[0],0,true,true,&stored[0]);
    assert(!split.clipped && split.pixels==250*140 && !stored[0].title);
    XImage *img=XGetImage(d,pm[0],0,0,250,140,AllPlanes,ZPixmap);
    assert(img && XGetPixel(img,20,10)==0xff431143 && XGetPixel(img,150,80)==0xff2488ac);
    XDestroyImage(img);
    acknowledge();
    XChangeProperty(d,body,style,XA_CARDINAL,32,PropModeReplace,(unsigned char *)v,3);
    drain();
    pair_slot(pm[0],pic[0],&stored[0],0,true,false,250*170);
    acknowledge();
    XFreeGC(d,gc);
    for (int i=0;i<2;++i) {
        XRenderFreePicture(d,pic[i]);
        XFreePixmap(d,pm[i]);
    }
    XDestroyWindow(d,title);
    XDestroyWindow(d,body);
    drain();
    assert(count==1 && sent[0].width==170);
    acknowledge();
    puts("PASS compact title: pair, unchanged move, slot history, title repaint, direct split and rejoin");
}

static unsigned long pixel(void) {
    XImage *img=XGetImage(d,root,120,110,1,1,AllPlanes,ZPixmap);
    assert(img);
    unsigned long color=XGetPixel(img,0,0)&0xffffff;
    XDestroyImage(img);
    return color;
}

static unsigned long mode(void) {
    Atom type;
    int bits;
    unsigned long count, remaining;
    unsigned char *data = NULL;
    assert(XGetWindowProperty(d,root,XInternAtom(d,"_XDESX_LIVE_STATE",False),0,1,
        False,XA_CARDINAL,&type,&bits,&count,&remaining,&data)==Success);
    assert(type==XA_CARDINAL && bits==32 && count==1);
    unsigned long result = *(unsigned long *)data;
    XFree(data);
    return result;
}

static void notify(XEvent *e, long request) {
    e->xclient.data.l[0]=request;
    layers_event(layers,e);
    layers_present(layers);
    drain();
}

static void settle(void) {
    struct timespec quiet = {.tv_nsec=400000000};
    nanosleep(&quiet,NULL);
    layers_present(layers);
    drain();
}

static void flush_stack(void) {
    drain();
    if (output.state==LIVE_PENDING) acknowledge();
    assert(output.state==LIVE_PRESENTED);
}

static void check_desktop(XEvent *request) {
    /* The application covers our sample point. Once its layer is live the
     * root underneath should be the desktop, even without another ACK. */
    tile=XCreateSimpleWindow(d,root,100,100,90,120,0,0,0x224466);
    tile2=XCreateSimpleWindow(d,root,100,100,60,60,0,0,0x998855);
    XMapWindow(d,tile);
    XLowerWindow(d,tile);
    XMapWindow(d,tile2);
    XLowerWindow(d,tile2);
    flush_stack();
    assert(count==1 && sent[0].width==170 && pixel()==0x224466);
    int prior=batches;
    GC gc=XCreateGC(d,tile,0,NULL);
    XSetForeground(d,gc,0x123456);
    XFillRectangle(d,tile,gc,20,10,1,1);
    drain();
    assert(pixel()==0x123456 && batches==prior);
    XMoveWindow(d,tile,300,200);
    flush_stack();
    assert(pixel()==0x998855 && count==1);
    XMoveWindow(d,tile,100,100);
    flush_stack();
    assert(pixel()==0x123456);
    /* Keep an intervening app in z order if a desktop is raised. */
    XRaiseWindow(d,tile);
    flush_stack();
    assert(count==2 && pixel()==0x998855);
    XLowerWindow(d,tile);
    flush_stack();
    assert(count==1 && pixel()==0x998855);
    XDestroyWindow(d,tile2);
    flush_stack();
    assert(pixel()==0x123456);
    notify(request,0);
    assert(mode()==0 && pixel()==0x345678);
    notify(request,1);
    assert(pixel()==0x345678);
    acknowledge();
    assert(count==1 && pixel()==0x123456);
    Window cover=XCreateSimpleWindow(d,root,0,0,500,500,0,0,0xffffff);
    XMapWindow(d,cover);
    flush_stack();
    prior=batches;
    XSetForeground(d,gc,0x654321);
    XFillRectangle(d,tile,gc,20,10,1,1);
    drain();
    assert(pixel()==0x123456 && batches==prior);
    XDestroyWindow(d,cover);
    flush_stack();
    assert(pixel()==0x654321);
    XFreeGC(d,gc);
    XDestroyWindow(d,tile);
    flush_stack();
    assert(count==1 && pixel()==0);
    tile=tile2=None;
    puts("PASS desktop plane: tile damage, move, overlap, restack, removal and fallback");
}

int main(void) {
    const char *name=getenv("XDESX_WM_TEST_DISPLAY");
    assert(name && getenv("DISPLAY") && !strcmp(name,getenv("DISPLAY")));
    d=XOpenDisplay(name);
    assert(d);
    root=DefaultRootWindow(d);
    XSelectInput(d,root,SubstructureNotifyMask|PropertyChangeMask);
    Window owner=XCreateSimpleWindow(d,root,0,0,1,1,0,0,0);
    assert(!setenv("XDESX_WM_DAMAGE","1",1));
    assert(!setenv("XDESX_WM_DIRECT","1",1));
    assert(!setenv("XDESX_WM_COMPACT","1",1));
    assert(!setenv("XDESX_WM_TRIAL","render",1));
    layers=layers_start(d,owner,desktop_window);
    assert(!unsetenv("XDESX_WM_TRIAL"));
    assert(layers);
    Window back=XCreateSimpleWindow(d,root,100,100,200,100,0,0,0xff0000);
    Window front=XCreateSimpleWindow(d,root,80,80,250,140,0,0,0x00ff00);
    Atom key=XInternAtom(d,"_XDESX_KEY",False);
    XChangeProperty(d,front,key,XA_STRING,8,PropModeReplace,
        (unsigned char *)"abcdef10000000000000000000000000",32);
    XChangeProperty(d,back,key,XA_STRING,8,PropModeReplace,
        (unsigned char *)"abcdef1000000000000000000000000G",32);
    XMapWindow(d,back);
    XMapWindow(d,front);
    drain();
    assert(pixel()==0x00ff00);
    XEvent e={.xclient={.type=ClientMessage,.window=root,.format=32,.data.l={1},
        .message_type=XInternAtom(d,"_XDESX_LIVE_STATE",False)}};
    /* Announcing Android readiness must not leave the XRender control. */
    e.xclient.data.l[0]=2;
    layers_event(layers,&e);
    layers_present(layers);
    assert(mode()==0 && !batches && pixel()==0x00ff00);
    e.xclient.data.l[0]=1;
    layers_event(layers,&e);
    layers_present(layers);
    assert(count==1 && sent[0].x==80 && pixel()==0x00ff00);
    assert(sent[0].xid==((uint32_t)front ^ 0xabcdef10u));
    check_damage(front);
    check_corner_pixels(front,back);
    LiveSource original=sent[0];
    acknowledge();
    assert(pixel()==0);
    /* A hidden repaint is visible when uncovered. No geometry-only move
     * invalidates the unchanged window, including under backpressure. */
    XSetWindowBackground(d,back,0x345678);
    XClearWindow(d,back);
    drain();
    if (output.state==LIVE_PENDING) acknowledge();
    geometry_only(front,410);
    assert(count==2 && sent[1].id==original.id && sent[1].version==original.version);
    assert(sent[0].x==100 && pixel()==0);
    int prior=batches;
    geometry_only(front,420);
    geometry_only(front,430);
    drain();
    assert(batches==prior);
    acknowledge();
    assert(batches==prior+1 && sent[1].x==430 && sent[1].version==original.version);
    acknowledge();
    XMoveWindow(d,front,430,80);
    XClearWindow(d,front);
    drain();
    assert(sent[1].id==original.id && sent[1].version>original.version);
    acknowledge();
    XResizeWindow(d,front,260,150);
    drain();
    assert(sent[1].id!=original.id && sent[1].width==260);
    acknowledge();
    XUnmapWindow(d,front);
    drain();
    assert(count==1 && sent[0].x==100);
    acknowledge();
    int old=opens;
    for (int round=0;round<10;++round) {
        old=opens;
        output.state=LIVE_FAILED;
        layers_present(layers);
        assert(pixel()==0x345678 && mode()==3);
        notify(&e,2); /* a real Surface became usable again */
        assert(opens==old+1 && mode()==1 && pixel()==0x345678);
        acknowledge();
        assert(mode()==2 && pixel()==0);
        notify(&e,2);
        assert(opens==old+1);
    }
    notify(&e,3); /* trim pressure */
    assert(mode()==3 && pixel()==0x345678);
    XClearWindow(d,back);
    drain();
    settle();
    assert(opens==old+1 && mode()==3);
    XResizeWindow(d,back,170,90);
    drain();
    settle();
    assert(opens==old+2 && count==1 && sent[0].width==170);
    acknowledge();
    notify(&e,0); /* late host notifications cannot override user intent */
    notify(&e,2);
    notify(&e,3);
    assert(opens==old+2 && mode()==0 && pixel()==0x345678);
    notify(&e,1);
    acknowledge();
    assert(mode()==2);

    check_paired_title();
    check_desktop(&e);
    Window windows[LIVE_MAX];
    for (int i=0;i<LIVE_MAX;i++) {
        windows[i]=XCreateSimpleWindow(d,root,30+8*i,8,3,3,0,0,0xfefefe);
        XMapWindow(d,windows[i]);
    }
    drain();
    if (output.state==LIVE_PENDING) acknowledge();
    old=opens;
    assert(mode()==3 && pixel()==0x345678);
    notify(&e,2);
    assert(opens==old); /* still over budget */
    XDestroyWindow(d,windows[0]);
    drain();
    settle();
    assert(opens==old+1 && count==LIVE_MAX);
    acknowledge();
    limited=true;
    XClearWindow(d,back);
    drain();
    assert(mode()==3);
    limited=false;
    XDestroyWindow(d,windows[1]);
    drain();
    notify(&e,0); /* cancel a pending resource retry */
    settle();
    assert(mode()==0 && opens==old+1);
    XCloseDisplay(d);
    puts("PASS independent stack: first ACK, occlusion, static moves, resize, 10 fallback/resume cycles, trim, manual lock");
}
