#ifndef XDESX_PROBE_PATTERN_H
#define XDESX_PROBE_PATTERN_H
#include "surface-protocol.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xrender.h>
#include <stdint.h>

typedef struct {
    Window window;
    Colormap colormap;
    Pixmap pixmap;
    Picture picture;
    GC gc;
} Pattern;

/* Manual redirection belongs to the running layers trial. Only name the
 * backing pixmap of an offscreen window created by this client. */
static int open_pattern(Display *d, Pattern *p, int depth, int width, int height) {
    Window root = DefaultRootWindow(d);
    XVisualInfo info;
    if (!XMatchVisualInfo(d,DefaultScreen(d),depth,TrueColor,&info)) return 0;
    XRenderPictFormat *format = XRenderFindVisualFormat(d,info.visual);
    if (!format || (depth == 32 && format->direct.alphaMask != 255)) return 0;
    p->colormap = XCreateColormap(d,root,info.visual,AllocNone);
    XSetWindowAttributes a = {.override_redirect=True,.colormap=p->colormap};
    p->window = XCreateWindow(d,root,-width-2,-height-2,width,height,0,depth,InputOutput,info.visual,
        CWColormap | CWOverrideRedirect | CWBackPixel | CWBorderPixel,&a);
    XMapWindow(d,p->window);
    p->pixmap = XCompositeNameWindowPixmap(d,p->window);
    p->picture = XRenderCreatePicture(d,p->pixmap,format,0,NULL);
    p->gc = XCreateGC(d,p->window,0,NULL);
    return p->gc && p->picture && p->pixmap;
}

static void close_pattern(Display *d, Pattern *p) {
    if (p->gc) XFreeGC(d,p->gc);
    if (p->picture) XRenderFreePicture(d,p->picture);
    if (p->pixmap) XFreePixmap(d,p->pixmap);
    if (p->window) XDestroyWindow(d,p->window);
    if (p->colormap) XFreeColormap(d,p->colormap);
}

static void paint_frame(Display *d, Pattern *p, int layer, int frame) {
    /* The third source is premultiplied amber. A fixed notch identifies the
     * top left, and the band moves in a different direction on each layer. */
    static const uint32_t base[] = {0xff245bcc,0xff11945b,0xaaa76610};
    static const uint32_t band[] = {0xff86d7ff,0xff86f7ba,0xe6e6c16a};
    XSetForeground(d,p->gc,base[layer]);
    XFillRectangle(d,p->window,p->gc,0,0,XD_WIDTH,XD_HEIGHT);
    XSetForeground(d,p->gc,band[layer]);
    int x = (frame*3) % (XD_WIDTH-12);
    if (layer==1)
        XFillRectangle(d,p->window,p->gc,0,(frame*2) % (XD_HEIGHT-12),XD_WIDTH,12);
    else
        XFillRectangle(d,p->window,p->gc,layer==0 ? x : XD_WIDTH-12-x,0,12,XD_HEIGHT);
    XSetForeground(d,p->gc,0xffffffff);
    XFillRectangle(d,p->window,p->gc,6,6,24,4);
    XFillRectangle(d,p->window,p->gc,6,6,4,14);
}

#endif
