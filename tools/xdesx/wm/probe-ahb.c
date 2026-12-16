/*
 * Android diagnostic, run as a separate X client while --layers is active.
 * Exercise the reverse of client.c's image import: X writes the redirected
 * window into an Android-owned render target. Only our own tiny test pattern
 * is CPU-readable. This is never part of a desktop refresh.
 */
#include <X11/Xlib.h>
#include <X11/Xlib-xcb.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xrender.h>
#include <android/hardware_buffer.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xcb/dri3.h>

enum { W = 32, H = 16 };

/* Private lorie DRI3 modifiers, shared with tod-glamor.c. A socket carries
 * the complete handle. It is not a single-plane dma-buf. */
#define XD3_RGBA UINT64_C(0x58443333)
#define XD3_FENCE UINT64_C(0x58443346)

static Pixmap import_target(xcb_connection_t *conn, Window root, AHardwareBuffer *target) {
    int pair[2];
    if (socketpair(AF_UNIX,SOCK_STREAM | SOCK_CLOEXEC,0,pair)) return None;
    int rc = AHardwareBuffer_sendHandleToUnixSocket(target,pair[0]);
    close(pair[0]);
    if (rc) {
        close(pair[1]);
        return None;
    }
    xcb_pixmap_t pix = xcb_generate_id(conn);
    /* XCB owns the receiving descriptor once the request is queued. */
    xcb_generic_error_t *error = xcb_request_check(conn,xcb_dri3_pixmap_from_buffers_checked(
        conn,pix,root,1,W,H,W*4,0,0,0,0,0,0,0,32,32,XD3_RGBA,&pair[1]));
    if (error) {
        fprintf(stderr,"AHB target import failed: X error %d\n",error->error_code);
        free(error);
        return None;
    }
    return pix;
}

static int wait_for_copy(xcb_connection_t *conn, Pixmap pix) {
    xcb_dri3_buffers_from_pixmap_reply_t *r = xcb_dri3_buffers_from_pixmap_reply(conn,
        xcb_dri3_buffers_from_pixmap(conn,pix),NULL);
    if (!r) return 0;
    int *fds = xcb_dri3_buffers_from_pixmap_reply_fds(conn,r);
    int ok = 0;
    if (r->modifier == XD3_FENCE && r->nfd == 1) {
        struct pollfd fd = {.fd=fds[0],.events=POLLIN};
        ok = poll(&fd,1,1500)==1 && (fd.revents & POLLIN) && !(fd.revents & (POLLERR|POLLNVAL));
    }
    for (int i=0; i<r->nfd; ++i) close(fds[i]);
    free(r);
    return ok;
}

static int pixels(AHardwareBuffer *target, uint32_t top, uint32_t bottom) {
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(target,&desc);
    void *base = NULL;
    if (AHardwareBuffer_lock(target,AHARDWAREBUFFER_USAGE_CPU_READ_RARELY,-1,NULL,&base)) return 0;
    int ok = 1;
    for (int y=0; y<H && ok; ++y) {
        uint32_t expected = y < H/2 ? top : bottom;
        for (int x=0; x<W; ++x) {
            uint8_t *p = (uint8_t *)base + 4*(y*desc.stride+x);
            uint32_t argb = ((uint32_t)p[3]<<24) | (p[0]<<16) | (p[1]<<8) | p[2];
            if (argb != expected) {
                fprintf(stderr,"AHB mismatch at %d,%d: %08x, expected %08x\n",x,y,argb,expected);
                ok = 0;
                break;
            }
        }
    }
    return AHardwareBuffer_unlock(target,NULL)==0 && ok;
}

static int pattern(Display *d, xcb_connection_t *conn, Pixmap pix, Picture dest,
                   AHardwareBuffer *target, int depth) {
    Window root = DefaultRootWindow(d);
    XVisualInfo info;
    if (!XMatchVisualInfo(d,DefaultScreen(d),depth,TrueColor,&info)) return 0;
    XRenderPictFormat *format = XRenderFindVisualFormat(d,info.visual);
    if (!format || (depth == 32 && format->direct.alphaMask != 255)) return 0;
    XSetWindowAttributes a = {.override_redirect=True,
        .colormap=XCreateColormap(d,root,info.visual,AllocNone)};
    Window w = XCreateWindow(d,root,-W-2,-H-2,W,H,0,depth,InputOutput,info.visual,
        CWColormap | CWOverrideRedirect | CWBackPixel | CWBorderPixel,&a);
    XMapWindow(d,w);
    Pixmap source = XCompositeNameWindowPixmap(d,w);
    Picture picture = XRenderCreatePicture(d,source,format,0,NULL);
    GC gc = XCreateGC(d,w,0,NULL);
    int ok = 1;
    for (int pass=0; pass<2 && ok; ++pass) {
        uint32_t solid = 0xffc33215, second = depth == 32 ? 0x80104072 : 0xff1184ec;
        uint32_t top = pass ? second : solid, bottom = pass ? solid : second;
        XSetForeground(d,gc,top);
        XFillRectangle(d,w,gc,0,0,W,H/2);
        XSetForeground(d,gc,bottom);
        XFillRectangle(d,w,gc,0,H/2,W,H/2);
        XRenderComposite(d,PictOpSrc,picture,None,dest,0,0,0,0,0,0,W,H);
        XFlush(d);
        ok = wait_for_copy(conn,pix) && pixels(target,top,bottom);
    }
    XFreeGC(d,gc);
    XRenderFreePicture(d,picture);
    XFreePixmap(d,source);
    XDestroyWindow(d,w);
    XFreeColormap(d,a.colormap);
    fprintf(stderr,"xdesx-wm AHB %d-bit pattern: %s\n",depth,ok?"PASS":"FAIL");
    return ok;
}

int probe_ahb(Display *d) {
    int major, minor;
    xcb_connection_t *conn = XGetXCBConnection(d);
    if (!conn || !XCompositeQueryVersion(d,&major,&minor) ||
        XGetSelectionOwner(d,XInternAtom(d,"_NET_WM_CM_S0",False))==None) {
        fputs("Start the layers trial on screen 0 before probing AHB.\n",stderr);
        return 1;
    }
    AHardwareBuffer_Desc desc = {.width=W,.height=H,.layers=1,
        .format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
               AHARDWAREBUFFER_USAGE_CPU_READ_RARELY};
    AHardwareBuffer *target = NULL;
    if (AHardwareBuffer_allocate(&desc,&target)) return 1;
    Pixmap pix = import_target(conn,DefaultRootWindow(d),target);
    int ok = 0;
    if (pix) {
        XRenderPictFormat *format = XRenderFindStandardFormat(d,PictStandardARGB32);
        if (format) {
            Picture dest = XRenderCreatePicture(d,pix,format,0,NULL);
            ok = pattern(d,conn,pix,dest,target,24) && pattern(d,conn,pix,dest,target,32);
            XRenderFreePicture(d,dest);
        }
        XFreePixmap(d,pix);
    }
    XSync(d,False);
    AHardwareBuffer_release(target);
    return ok ? 0 : 1;
}
