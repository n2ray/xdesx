#include <X11/extensions/Xrender.h>

/* A temporary, X-owned background survives Expose, buffer-table resets and
 * another resize before the new Android display submits its first frame. */
struct resize_hold { Pixmap pix; int w,h; };

static void hold_resize(Display *d,Window win,struct resize_hold *hold,
                        Pixmap src,int sw,int sh,int w,int h) {
    if (!src) { src=hold->pix; sw=hold->w; sh=hold->h; }
    if (!src || w<=0 || h<=0 || w>32767 || h>32767 || (long)w*h>16777216) return;
    XRenderPictFormat *format=XRenderFindStandardFormat(d,PictStandardRGB24);
    if (!format) return;
    Pixmap next=XCreatePixmap(d,win,w,h,24);
    Picture from=XRenderCreatePicture(d,src,format,0,NULL);
    Picture to=XRenderCreatePicture(d,next,format,0,NULL);
    XTransform scale={{{XDoubleToFixed((double)sw/w),0,0},
                       {0,XDoubleToFixed((double)sh/h),0},
                       {0,0,XDoubleToFixed(1)}}};
    XRenderSetPictureTransform(d,from,&scale);
    XRenderComposite(d,PictOpSrc,from,None,to,0,0,0,0,0,0,w,h);
    XRenderFreePicture(d,from);
    XRenderFreePicture(d,to);
    XSetWindowBackgroundPixmap(d,win,next);
    XClearWindow(d,win);
    if (hold->pix) XFreePixmap(d,hold->pix);
    *hold=(struct resize_hold){next,w,h};
    XFlush(d);
}

static void release_resize(Display *d,Window win,struct resize_hold *hold) {
    if (!hold->pix) return;
    XSetWindowBackground(d,win,0); // Changing the background leaves the new frame intact.
    XFreePixmap(d,hold->pix);
    *hold=(struct resize_hold){0};
}
