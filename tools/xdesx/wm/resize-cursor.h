#include <X11/Xcursor/Xcursor.h>

/* Core corner glyphs aim at the outer tip. Use double-ended arrows whose
 * middle pixel is always the resize point, including without installed art. */
static XcursorImage *resize_arrow(int axis,int size) {
    static const char *names[]={"xdesx-wm-nwse","xdesx-wm-ns","xdesx-wm-nesw","xdesx-wm-ew"};
    XcursorImage *im=XcursorLibraryLoadImage(names[axis],"Xdesx",size);
    if (im && (im->width!=(unsigned)size || im->height!=(unsigned)size)) {
        XcursorImageDestroy(im);
        im=NULL;
    }
    if (!im) {
        im=XcursorImageCreate(size,size);
        if (!im) return NULL;
        static const double dx[]={0.707107,0,0.707107,1};
        static const double dy[]={0.707107,1,-0.707107,0};
        for (int y=0;y<size;y++) for (int x=0;x<size;x++) {
            double px=(x-size/2)*24.0/size, py=(y-size/2)*24.0/size;
            double along=px*dx[axis]+py*dy[axis], across=py*dx[axis]-px*dy[axis];
            if (along<0) along=-along;
            if (across<0) across=-across;
            /* Squared distance to the shaft and the nearest arrowhead arm. */
            double tip=along>9 ? along-9 : 0;
            double dist=tip*tip+across*across;
            double t=(9-along+across)/2;
            if (t<0) t=0;
            if (t>4) t=4;
            double a=along-9+t,b=across-t, arm=a*a+b*b;
            if (arm<dist) dist=arm;
            im->pixels[y*size+x]=dist<=0.85*0.85 ? 0xff242428U :
                                 dist<=1.75*1.75 ? 0xffffffffU : 0;
        }
    }
    im->xhot=im->width/2;
    im->yhot=im->height/2;
    return im;
}

static void update_resize_cursors(void) {
    int size=(24*panel_scale+50)/100;
    Cursor next[4]={None};
    for (int i=0;i<4;i++) {
        XcursorImage *im=resize_arrow(i,size);
        if (im) {
            next[i]=XcursorImageLoadCursor(display,im);
            XcursorImageDestroy(im);
        }
        if (!next[i]) {
            for (int j=0;j<i;j++) XFreeCursor(display,next[j]);
            return;
        }
    }
    for (int i=0;i<4;i++) {
        if (resize_cursor[i]) XFreeCursor(display,resize_cursor[i]);
        resize_cursor[i]=resize_cursor[i+4]=next[i];
    }
    EACH(c) for (int i=0;i<5;i++) {
        int dir=c->hover_dir[i];
        if (c->frame[i] && dir>=0 && dir<MOVE)
            XDefineCursor(display,c->frame[i],resize_cursor[dir]);
    }
    if (drag.target.xid && drag.direction<MOVE)
        XChangeActivePointerGrab(display,ButtonReleaseMask|ButtonPressMask|PointerMotionMask,
                                 resize_cursor[drag.direction],CurrentTime);
}
