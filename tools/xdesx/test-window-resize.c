// Host Xvfb test. Real Android imports and release fences require a device.
#include <assert.h>
#include <stdio.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include "../../lorie-app/src/main/assets/xdesx/window-resize.h"
#include "../../lorie-app/src/main/assets/xdesx/window-buffers.h"

static void check(Display *d,Window win,int w,int h,unsigned long left,unsigned long right) {
    XImage *image=XGetImage(d,win,0,0,w,h,AllPlanes,ZPixmap);
    assert(image);
    for (int y=0;y<h;y++)
        for (int x=0;x<w;x++)
            assert(XGetPixel(image,x,y)==(x<w/2?left:right));
    XDestroyImage(image);
}

int main(void) {
    Display *d=XOpenDisplay(NULL);
    assert(d && DefaultDepth(d,DefaultScreen(d))==24);
    Window win=XCreateSimpleWindow(d,DefaultRootWindow(d),0,0,32,24,0,0,0);
    XMapWindow(d,win);
    GC gc=XCreateGC(d,win,0,NULL);
    Pixmap frame=XCreatePixmap(d,win,32,24,24);
    XSetForeground(d,gc,0x1267bc);
    XFillRectangle(d,frame,gc,0,0,16,24);
    XSetForeground(d,gc,0xdc9865);
    XFillRectangle(d,frame,gc,16,0,16,24);
    struct android_buffer imports[3]={
        {3,XCreatePixmap(d,win,32,24,24),32,24},
        {UINT64_C(0x100000005),frame,32,24},
        {7,XCreatePixmap(d,win,32,24,24),32,24}
    };
    int count=3,shown=1;
    trim_android_buffers(d,imports,&count,&shown,7);
    trim_android_buffers(d,imports,&count,&shown,99);
    assert(count==3 && shown==1);
    trim_android_buffers(d,imports,&count,&shown,UINT64_C(0x100000005));
    assert(count==1 && shown==0 && imports[shown].pix==frame);
    XCopyArea(d,imports[shown].pix,win,gc,0,0,32,24,0,0);
    check(d,win,32,24,0x1267bc,0xdc9865);
    struct resize_hold hold={0};
    XResizeWindow(d,win,96,60);
    hold_resize(d,win,&hold,frame,32,24,96,60);
    shown=-1;
    imports[count++]=(struct android_buffer){9,XCreatePixmap(d,win,32,24,24),32,24};
    trim_android_buffers(d,imports,&count,&shown,UINT64_C(0x100000005));
    assert(count==1 && shown==-1 && imports[0].pix==frame);
    XFreePixmap(d,frame); // The next reader resets the Android import table.
    check(d,win,96,60,0x1267bc,0xdc9865);
    XClearArea(d,win,12,8,63,38,True); // Expose must not uncover a black rectangle.
    check(d,win,96,60,0x1267bc,0xdc9865);
    XResizeWindow(d,win,20,16); // No matching frame has arrived yet.
    hold_resize(d,win,&hold,None,96,60,20,16);
    check(d,win,20,16,0x1267bc,0xdc9865);
    XSetForeground(d,gc,0x778899);
    XFillRectangle(d,win,gc,0,0,20,16);
    release_resize(d,win,&hold);
    assert(!hold.pix);
    check(d,win,20,16,0x778899,0x778899);
    XClearWindow(d,win);
    check(d,win,20,16,0,0);
    XFreeGC(d,gc);
    XDestroyWindow(d,win);
    XCloseDisplay(d);
    puts("Android window resize background passed");
    return 0;
}
