/* A real redirected X11 stack with a controllable presentation callback.
 * Inspect the actual root on either side of the ACK, not just WM metadata. */
#define _POSIX_C_SOURCE 200809L
#include "layers.h"
#include "live-output.h"
#include "live-protocol.h"
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct LiveOutput { enum LiveState state; };
static struct LiveOutput output;
static LiveSource sent[LIVE_MAX];
static int count, batches;
static Display *d;
static Window root;
static Layers *layers;

LiveOutput *live_open(Display *display) {
    assert(display==d);
    output.state=LIVE_READY_TO_SEND;
    return &output;
}
int live_fd(LiveOutput *out) { (void)out; return -1; }
enum LiveState live_poll(LiveOutput *out) { return out->state; }
void live_close(LiveOutput *out) { out->state=LIVE_FAILED; }
bool live_send(LiveOutput *out,int w,int h,const LiveSource *items,int n) {
    assert(w==1280 && h==720 && n>=0 && n<=LIVE_MAX);
    assert(out->state==LIVE_READY_TO_SEND || out->state==LIVE_PRESENTED);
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

static unsigned long pixel(void) {
    XImage *img=XGetImage(d,root,120,110,1,1,AllPlanes,ZPixmap);
    assert(img);
    unsigned long color=XGetPixel(img,0,0)&0xffffff;
    XDestroyImage(img);
    return color;
}

int main(void) {
    const char *name=getenv("XDESX_WM_TEST_DISPLAY");
    assert(name && getenv("DISPLAY") && !strcmp(name,getenv("DISPLAY")));
    d=XOpenDisplay(name);
    assert(d);
    root=DefaultRootWindow(d);
    XSelectInput(d,root,SubstructureNotifyMask|PropertyChangeMask);
    Window owner=XCreateSimpleWindow(d,root,0,0,1,1,0,0,0);
    layers=layers_start(d,owner);
    assert(layers);
    Window back=XCreateSimpleWindow(d,root,100,100,200,100,0,0,0xff0000);
    Window front=XCreateSimpleWindow(d,root,80,80,250,140,0,0,0x00ff00);
    XMapWindow(d,back);
    XMapWindow(d,front);
    drain();
    assert(pixel()==0x00ff00);
    XEvent e={.xclient={.type=ClientMessage,.window=root,.format=32,.data.l={1},
        .message_type=XInternAtom(d,"_XDESX_LIVE_STATE",False)}};
    layers_event(layers,&e);
    layers_present(layers);
    assert(count==1 && sent[0].x==80 && pixel()==0x00ff00);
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
    output.state=LIVE_FAILED;
    layers_present(layers);
    assert(pixel()==0x345678);
    XCloseDisplay(d);
    puts("PASS independent stack: first ACK, occlusion, static moves, coalescing, resize, unmap, full fallback");
}
