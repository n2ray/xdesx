#ifndef XDESX_CORNER_PAINT_H
#define XDESX_CORNER_PAINT_H

#include <X11/extensions/Xrender.h>
#include <stdbool.h>

/* The A8 picture holds two mirrored corners. Its upper half masks the
 * client, its lower half masks the border. No full-size mask or new layer. */
typedef struct {
    Picture mask, ink;
    int radius, stroke;
    bool top;
} CornerPaint;

static inline void paint_corners(Display *d, const CornerPaint *c, Picture source,
        Picture target, int op, int x, int y, int width, int height) {
    int r=c->radius, dy=c->top ? 0 : height-r;
    for (int i=0;i<2;++i) {
        int dx=i ? width-r : 0;
        XRenderComposite(d,op,source,c->mask,target,dx,dy,i*r,0,x+dx,y+dy,r,r);
        XRenderComposite(d,PictOpOver,c->ink,c->mask,target,0,0,i*r,r,x+dx,y+dy,r,r);
    }
}
#endif
