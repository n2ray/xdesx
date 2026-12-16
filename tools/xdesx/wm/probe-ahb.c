/*
 * Android diagnostic, run as a separate X client while --layers is active.
 * Exercise the reverse of client.c's image import: X writes the redirected
 * window into an Android-owned render target. Only the small calibration
 * image is CPU-readable. The optional display probe uses its own windows.
 */
#include <X11/Xlib.h>
#include <X11/Xlib-xcb.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xrender.h>
#include <android/hardware_buffer.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <xcb/dri3.h>
#include "probe-pattern.h"
#include "live-output.h"

enum { W = 32, H = 16 };

/* Private lorie DRI3 modifiers, shared with tod-glamor.c. A socket carries
 * the complete handle. It is not a single-plane dma-buf. */
#define XD3_RGBA UINT64_C(0x58443333)
#define XD3_FENCE UINT64_C(0x58443346)

Pixmap ahb_import(Display *d, AHardwareBuffer *target) {
    xcb_connection_t *conn = XGetXCBConnection(d);
    if (!conn || xcb_connection_has_error(conn)) return None;
    Window root = DefaultRootWindow(d);
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(target,&desc);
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
        conn,pix,root,1,desc.width,desc.height,desc.width*4,0,0,0,0,0,0,0,32,32,XD3_RGBA,&pair[1]));
    if (error) {
        fprintf(stderr,"AHB target import failed: X error %d\n",error->error_code);
        free(error);
        return None;
    }
    return xcb_connection_has_error(conn) ? None : pix;
}

/* Export the completion point after the last ordered XRender request. The
 * diagnostic waits inline; the live presenter polls it on its IPC thread. */
int ahb_copy_fence(Display *d, Pixmap pix) {
    xcb_connection_t *conn = XGetXCBConnection(d);
    if (!conn) return -1;
    XFlush(d);
    xcb_dri3_buffers_from_pixmap_reply_t *r = xcb_dri3_buffers_from_pixmap_reply(conn,
        xcb_dri3_buffers_from_pixmap(conn,pix),NULL);
    if (!r) return -1;
    int *fds = xcb_dri3_buffers_from_pixmap_reply_fds(conn,r);
    int fence = -1;
    if (r->modifier == XD3_FENCE && r->nfd == 1) fence = fds[0];
    else for (int i=0; i<r->nfd; ++i) close(fds[i]);
    free(r);
    return fence;
}

static int wait_for_copy(Display *d, Pixmap pix) {
    /* tod-glamor may return a readable /dev/null after glFinish. Wait here
     * and never pass that descriptor to Android as a sync_file. */
    struct pollfd fd = {.fd=ahb_copy_fence(d,pix),.events=POLLIN};
    if (fd.fd < 0) return 0;
    int ok = poll(&fd,1,1500)==1 && fd.revents == POLLIN;
    close(fd.fd);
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

static int pattern(Display *d, Pixmap pix, Picture dest,
                   AHardwareBuffer *target, int depth) {
    Pattern p = {0};
    int ok = open_pattern(d,&p,depth,W,H);
    for (int pass=0; pass<2 && ok; ++pass) {
        uint32_t solid = 0xffc33215, second = depth == 32 ? 0x80104072 : 0xff1184ec;
        uint32_t top = pass ? second : solid, bottom = pass ? solid : second;
        XSetForeground(d,p.gc,top);
        XFillRectangle(d,p.window,p.gc,0,0,W,H/2);
        XSetForeground(d,p.gc,bottom);
        XFillRectangle(d,p.window,p.gc,0,H/2,W,H/2);
        XRenderComposite(d,PictOpSrc,p.picture,None,dest,0,0,0,0,0,0,W,H);
        ok = wait_for_copy(d,pix) && pixels(target,top,bottom);
    }
    close_pattern(d,&p);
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
    Pixmap pix = ahb_import(d,target);
    int ok = 0;
    if (pix) {
        XRenderPictFormat *format = XRenderFindStandardFormat(d,PictStandardARGB32);
        if (format) {
            Picture dest = XRenderCreatePicture(d,pix,format,0,NULL);
            ok = pattern(d,pix,dest,target,24) && pattern(d,pix,dest,target,32);
            XRenderFreePicture(d,dest);
        }
        XFreePixmap(d,pix);
    }
    XSync(d,False);
    AHardwareBuffer_release(target);
    return ok ? 0 : 1;
}

typedef struct {
    AHardwareBuffer *buffer;
    Pixmap pixmap;
    Picture picture;
} Target;

static int expect_byte(int fd, uint8_t expected) {
    uint8_t byte;
    return recv(fd,&byte,1,0) == 1 && byte == expected;
}

bool ahb_connect(int fd, const char *request, uint8_t ready) {
    const char *name = getenv("XDESK_MENU");
    struct sockaddr_un addr = {.sun_family=AF_UNIX};
    if (!name || !*name || strlen(name) > sizeof(addr.sun_path)-1) return false;
    size_t n = strlen(name);
    memcpy(addr.sun_path+1,name,n);
    struct timeval timeout = {.tv_sec=3};
    struct ucred peer;
    socklen_t len = sizeof(peer);
    size_t request_len = strlen(request);
    /* No binary data until the controller has stopped reading text commands. */
    if (setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout)) ||
        setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)) ||
        connect(fd,(struct sockaddr *)&addr,offsetof(struct sockaddr_un,sun_path)+1+n) ||
        getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&peer,&len) || len != sizeof(peer) || peer.uid != getuid() ||
        send(fd,request,request_len,MSG_NOSIGNAL) != (ssize_t)request_len ||
        !expect_byte(fd,ready)) return false;
    return true;
}

/* probe_ahb has already verified the pixel layout on this connection. The
 * controller owns presentation. It acknowledges frame n only after Android
 * has released n-1, so that slot may be written again for n+1. */
int probe_surface(Display *d) {
    _Static_assert(XD_LAYERS==3 && XD_SLOTS==2 && XD_FRAMES<=256,"surface probe layout");
    xcb_connection_t *conn = XGetXCBConnection(d);
    XRenderPictFormat *format = XRenderFindStandardFormat(d,PictStandardARGB32);
    AHardwareBuffer_Desc desc = {.width=XD_WIDTH,.height=XD_HEIGHT,.layers=1,
        .format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
               AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY};
    Pattern sources[XD_LAYERS] = {0};
    Target targets[XD_SLOTS][XD_LAYERS] = {0};
    int fd = -1, frame = 0, ok = 0;
    const char *stage = "window setup";
    if (!conn || !format) goto end;
    for (int i=0; i<XD_LAYERS; ++i)
        if (!open_pattern(d,&sources[i],i==2 ? 32 : 24,XD_WIDTH,XD_HEIGHT)) goto end;
    stage = "target import";
    for (int slot=0; slot<XD_SLOTS; ++slot) {
        for (int i=0; i<XD_LAYERS; ++i) {
            Target *t = &targets[slot][i];
            if (AHardwareBuffer_allocate(&desc,&t->buffer)) goto end;
            t->pixmap = ahb_import(d,t->buffer);
            if (!t->pixmap) goto end;
            t->picture = XRenderCreatePicture(d,t->pixmap,format,0,NULL);
            if (!t->picture) goto end;
        }
    }
    XSync(d,False);
    stage = "controller handshake";
    fd = socket(AF_UNIX,SOCK_STREAM | SOCK_CLOEXEC,0);
    if (fd < 0 || !ahb_connect(fd,XD_REQUEST,XD_READY)) goto end;
    stage = "buffer handshake";
    for (int slot=0; slot<XD_SLOTS; ++slot)
        for (int i=0; i<XD_LAYERS; ++i)
            if (AHardwareBuffer_sendHandleToUnixSocket(targets[slot][i].buffer,fd) ||
                !expect_byte(fd,XD_READY)) goto end;
    for (; frame<XD_FRAMES; ++frame) {
        Target *out = targets[frame % XD_SLOTS];
        for (int i=0; i<XD_LAYERS; ++i) {
            paint_frame(d,&sources[i],i,frame);
            XRenderComposite(d,PictOpSrc,sources[i].picture,None,out[i].picture,
                             0,0,0,0,0,0,XD_WIDTH,XD_HEIGHT);
        }
        stage = "X completion";
        for (int i=0; i<XD_LAYERS; ++i)
            if (!wait_for_copy(d,out[i].pixmap)) goto end;
        stage = "frame acknowledgement";
        uint8_t id = frame;
        if (send(fd,&id,1,MSG_NOSIGNAL) != 1 || !expect_byte(fd,id)) goto end;
    }
    ok = 1;
end:
    if (fd >= 0) close(fd);
    for (int slot=0; slot<XD_SLOTS; ++slot) {
        for (int i=0; i<XD_LAYERS; ++i) {
            Target *t = &targets[slot][i];
            if (t->picture) XRenderFreePicture(d,t->picture);
            if (t->pixmap) XFreePixmap(d,t->pixmap);
            if (t->buffer) AHardwareBuffer_release(t->buffer);
        }
    }
    for (int i=0; i<XD_LAYERS; ++i) close_pattern(d,&sources[i]);
    XSync(d,False);
    if (ok) fprintf(stderr,"xdesx-wm surface: PASS (%d frames)\n",frame);
    else fprintf(stderr,"xdesx-wm surface: FAIL (%s, frame %d)\n",stage,frame);
    return ok ? 0 : 1;
}
