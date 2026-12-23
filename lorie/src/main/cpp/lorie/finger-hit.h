/* SPDX-License-Identifier: GPL-3.0-only
 * All coordinates are X pixels. A single physical dp is scaled at contact.
 * Keep visual cores and destructive controls inviolate. */
#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <stdint.h>
static inline int finger_ceil(float value) {
    int n=(int)value;
    return n+(n<value);
}
enum { FINGER_X=1, FINGER_Y=2, FINGER_CORNER=3, FINGER_TITLE=4, FINGER_BUTTON=5, FINGER_CONTROL=6 };
typedef struct {
    unsigned id;
    int kind, x, y, left, top, right, bottom;
} FingerHit;

static inline int finger_bound(int x,int a,int b) { return x<a?a:x>b?b:x; }
static inline bool finger_rect(int x,int y,int l,int t,int r,int b) {
    return x>=l && x<r && y>=t && y<b;
}

/* Index 0 is Close. The normal buttons can borrow at most 6 dp from
 * each other, never the central 3/4 of a slot or the Close slot. */
static inline FingerHit finger_frame(unsigned id,int x,int y,float dp,int l,int t,int w,int h,
        int bottom,int buttons,int menu,bool resize) {
    const int r=l+w, pad=finger_ceil(8*dp), inner=finger_ceil(4*dp), corner=finger_ceil(12*dp);
    if (w<1 || h<8 || menu<0 || menu>w || bottom<=t+h || buttons<0 || buttons>4 || buttons*h>w)
        return (FingerHit){0};
    if (finger_rect(x,y,l,t+h/8,r,t+h)) {
        int slot=(r-1-x)/h;
        if (slot<buttons) {
            int a=r-(slot+1)*h, b=r-slot*h;
            int give=finger_bound((int)(6*dp),0,h/8);
            int extra=finger_bound((int)(20*dp)-h/2,0,pad);
            return (FingerHit){id,FINGER_BUTTON,x,y,
                a-(slot==0?0:slot+1<buttons?give:extra),t+h/8,b+(slot>1?give:0),t+h};
        }
        int reach=finger_bound((int)(20*dp),h/3,h/3+pad);
        if (menu>0 && menu<w && abs(x-l-menu)<reach)
            return (FingerHit){id,FINGER_BUTTON,l+menu,t+h/2,l+menu-reach,t+h/8,
                    finger_bound(l+menu+reach,l,r-buttons*h),t+h};
        int extension=finger_bound((int)(20*dp)-h/2,0,pad);
        if (buttons>1 && x>=r-buttons*h-extension)
            return (FingerHit){id,FINGER_BUTTON,r-buttons*h+h/2,t+h/2,
                    r-buttons*h-extension,t+h/8,r-(buttons-1)*h,t+h};
    }
    if (resize) {
        bool left=abs(x-l)<=corner && x<l+w/2, right=abs(x-r)<=corner && !left;
        bool top=abs(y-t)<=corner && y<(bottom+t)/2, low=abs(y-bottom)<=corner && !top;
        int gx=left?l-1:r, gy=top?t-1:bottom;
        if ((left||right) && (top||low)) return (FingerHit){id,FINGER_CORNER,left?l:r-1,gy,0,0,0,0};
        if (y>=t && y<bottom && ((x>=l-pad && x<l+inner)||(x>=r-inner && x<r+pad)))
            return (FingerHit){id,FINGER_X,gx,finger_bound(y,t+h/2,bottom-h/2-1),0,0,0,0};
        if (x>=l && x<r && ((y>=t-pad && y<t+inner)||(y>=bottom-inner && y<bottom+pad)))
            return (FingerHit){id,FINGER_Y,finger_bound(x,l+h/2,r-h/2-1),gy,0,0,0,0};
    }
    if (finger_rect(x,y,l,t+h/8,r,t+h)) return (FingerHit){id,FINGER_TITLE,x,y,0,0,0,0};
    return (FingerHit){0};
}

/* The GTK host exports only mapped controls. Negative widths are guards:
 * an exact click is left alone and nearby targets cannot borrow the core. */
static inline FingerHit finger_controls(unsigned id,int x,int y,float dp,int ox,int oy,
                                      const int32_t *rects,unsigned count) {
    int best=-1, distance=0, pad=finger_ceil(8*dp);
    x-=ox; y-=oy;
    for (unsigned i=0;i<count;i+=4) {
        int l=rects[i],t=rects[i+1],w=rects[i+2],h=rects[i+3];
        if (l<0 || l>65535 || t<0 || t>65535 || w>65535 || w< -65535 || !w || h<1 || h>65535)
            return (FingerHit){0};
        int dx=x-finger_bound(x,l,l+abs(w)-1),dy=y-finger_bound(y,t,t+h-1);
        if (!dx && !dy && w<0) return (FingerHit){0};
        if (w<0 || abs(dx)>finger_bound((int)(20*dp)-w/2,0,pad) ||
                abs(dy)>finger_bound((int)(20*dp)-h/2,0,pad)) continue;
        int d=dx*dx+dy*dy;
        if (best<0 || d<distance) { best=(int)i;distance=d; }

    }
    if (best<0) return (FingerHit){0};
    int l=rects[best],t=rects[best+1],r=l+rects[best+2],b=t+rects[best+3];
    int give=(int)(6*dp);
    int a=l-pad,z=r+pad,u=t-pad,v=b+pad;
    for (unsigned i=0;i<count;i+=4) {
        if (i==(unsigned)best) continue;
        int ml=rects[i],mt=rects[i+1],mr=ml+abs(rects[i+2]),mb=mt+rects[i+3];
        if (mb>t && mt<b) {
            if (mr<=l && l-mr<=2*pad) {
                int split=(mr+l)/2;
                a=finger_bound(split-(rects[i+2]>0?give:0),mr,l);
            }
            if (ml>=r && ml-r<=2*pad) {
                int split=(ml+r)/2;
                z=finger_bound(split+(rects[i+2]>0?give:0),r,ml);
            }
        }
        if (mr>l && ml<r) {
            if (mb<=t && mb>u) u=mb;
            if (mt>=b && mt<v) v=mt;
        }
    }
    if (!finger_rect(x,y,a,u,z,v)) return (FingerHit){0};
    return (FingerHit){id,FINGER_CONTROL,ox+finger_bound(x,l,r-1),oy+finger_bound(y,t,b-1),
                      ox+a,oy+u,ox+z,oy+v};
}
