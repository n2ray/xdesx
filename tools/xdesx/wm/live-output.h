#ifndef XDESX_LIVE_OUTPUT_H
#define XDESX_LIVE_OUTPUT_H

#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrender.h>
#include <stdbool.h>
#include <stdint.h>
#include "corner-paint.h"
#include "live-protocol.h"

/* Every slot keeps the union of damage since its last copy. A missing
 * region means that slot has no usable history and needs a full copy.
 * The regions live on the X server, in unscaled pixmap coordinates. */
typedef struct {
    XserverRegion stale[LIVE_CAP_SLOTS];
    unsigned updates[LIVE_CAP_SLOTS];
} LiveDamage;

static inline void live_reset_damage(Display *d, LiveDamage *damage) {
    for (int i=0; i<LIVE_CAP_SLOTS; ++i) {
        if (damage->stale[i]) XFixesDestroyRegion(d,damage->stale[i]);
    }
    *damage=(LiveDamage){0};
}

static inline void live_accumulate_damage(Display *d, LiveDamage *damage, XserverRegion area) {
    for (int i=0; i<LIVE_CAP_SLOTS; ++i) {
        XserverRegion stale=damage->stale[i];
        if (!stale) continue;
        /* Bound work if the consumer stalls while the window animates. */
        if (++damage->updates[i] > 16) {
            XFixesDestroyRegion(d,stale);
            damage->stale[i]=None;
        } else XFixesUnionRegion(d,stale,stale,area);
    }
}

typedef struct LiveOutput LiveOutput;
typedef struct {
    Picture picture;
    XserverRegion edge;
    XRenderColor outline;
    CornerPaint corners;
    uint64_t version;
    int height;
} LiveTitle;
typedef struct { uint64_t body, title; } LiveVersions;
typedef struct {
    uint32_t id;      /* Unique to this pixmap lifetime, including resize/remap. */
    uint32_t xid;     /* Generation-tagged direct proxy token, or 0. */
    uint64_t version; /* Content or shape change, independent of geometry. */
    LiveDamage *damage; /* WM thread only. Never retained by the IPC worker. */
    Picture picture;
    XserverRegion cutout, edge;
    XRenderColor outline;
    CornerPaint corners;
    LiveTitle title; /* Optional title at row zero, included in height. */
    int x, y, width, height;
    bool opaque;
} LiveSource;

/* Shared with the Xvfb pixel tests. Paint into the existing ARGB slot.
 * Clear just the holes after copying, avoiding a full transparent pass for
 * every decorated window and keeping the client pixmap untouched. */
static inline void live_copy_band(Display *d, Picture target, Picture picture, XserverRegion clip,
        XserverRegion edge, const XRenderColor *outline, const CornerPaint *corners,
        int y, int width, int height) {
    if (clip) XFixesSetPictureClipRegion(d,target,0,y,clip);
    XRenderComposite(d,PictOpSrc,picture,None,target,0,0,0,0,0,y,width,height);
    if (clip) XFixesSetPictureClipRegion(d,target,0,0,None);
    if (edge) {
        XFixesSetPictureClipRegion(d,target,0,y,edge);
        XRenderFillRectangle(d,PictOpSrc,target,outline,0,y,width,height);
        XFixesSetPictureClipRegion(d,target,0,0,None);
    }
    if (corners->mask) paint_corners(d,corners,picture,target,PictOpSrc,0,y,width,height);
}

static inline void live_copy_picture(Display *d, Picture target, const LiveSource *src, XserverRegion clip) {
    int y=src->title.height;
    live_copy_band(d,target,src->picture,clip,src->edge,&src->outline,&src->corners,
                   y,src->width,src->height-y);
    if (src->cutout) {
        XRenderColor clear={0};
        XFixesSetPictureClipRegion(d,target,0,y,src->cutout);
        XRenderFillRectangle(d,PictOpClear,target,&clear,0,y,src->width,src->height-y);
        XFixesSetPictureClipRegion(d,target,0,0,None);
    }
}

typedef struct {
    int64_t pixels; /* Requested content area, -1 for an unsampled clip. */
    bool clipped;
} LiveCopy;

static inline LiveCopy live_copy_slot(Display *d, Picture target, const LiveSource *src,
                                      unsigned slot, bool fresh, bool sample) {
    LiveDamage *damage=src->damage;
    if (damage && fresh) live_reset_damage(d,damage);
    XserverRegion clip=damage && damage->updates[slot] ? damage->stale[slot] : None;
    LiveCopy copy={.pixels=clip ? -1 : (int64_t)src->width*(src->height-src->title.height),.clipped=clip!=None};
    /* Fetching rectangles is a round trip. Only diagnostic samples need it. */
    if (clip && sample) {
        int n=0;
        XRectangle *rects=XFixesFetchRegion(d,clip,&n);
        if (rects) {
            copy.pixels=0;
            for (int i=0; i<n; ++i)
                copy.pixels+=(int64_t)rects[i].width*rects[i].height;
            XFree(rects);
        }
    }
    live_copy_picture(d,target,src,clip);
    if (damage) {
        if (damage->stale[slot]) XFixesSetRegion(d,damage->stale[slot],NULL,0);
        else damage->stale[slot]=XFixesCreateRegion(d,NULL,0);
        damage->updates[slot]=0;
    }
    return copy;
}

/* A geometry-only move touches neither band. A title repaint may pick
 * the older body slot, so compare both versions against that exact slot. */
static inline LiveCopy live_update_slot(Display *d, Picture target, const LiveSource *src,
        unsigned slot, bool fresh, bool sample, LiveVersions *stored) {
    LiveCopy work={0};
    const LiveTitle *title=&src->title;
    if (fresh || !title->height || stored->body!=src->version)
        work=live_copy_slot(d,target,src,slot,fresh,sample);
    if (title->height && (fresh || stored->title!=title->version)) {
        live_copy_band(d,target,title->picture,None,title->edge,&title->outline,
                       &title->corners,0,src->width,title->height);
        if (work.pixels>=0) work.pixels+=(int64_t)title->height*src->width;
    }
    *stored=(LiveVersions){src->version,title->version};
    return work;
}

enum LiveState { LIVE_FAILED, LIVE_CONNECTING, LIVE_READY_TO_SEND, LIVE_PENDING, LIVE_PRESENTED };

LiveOutput *live_open(Display *d);
/* Watch for POLLIN on this fd. Only live_poll consumes the notification. */
int live_fd(LiveOutput *out);
enum LiveState live_poll(LiveOutput *out);
/* Submit from READY_TO_SEND or PRESENTED. Exact repeats stay PRESENTED. */
bool live_send(LiveOutput *out, int width, int height, const LiveSource *sources, int count);
/* Only meaningful if live_send failed because allocating the stack was
 * impossible. A protocol or device error must not trigger resize retries. */
bool live_limited(const LiveOutput *out);
void live_close(LiveOutput *out);

#ifdef __ANDROID__
/* Shared with the one-shot calibration in probe-ahb.c. */
struct AHardwareBuffer;
Pixmap ahb_import(Display *d, struct AHardwareBuffer *target);
int ahb_copy_fence(Display *d, Pixmap pix);
bool ahb_connect(int fd, const char *request, uint8_t ready);
#endif
#endif
