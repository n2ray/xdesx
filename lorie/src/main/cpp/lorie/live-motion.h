#ifndef XDESX_LIVE_MOTION_H
#define XDESX_LIVE_MOTION_H
#include <stdbool.h>
#ifdef __ANDROID__
#include <pthread.h>
#include <dlfcn.h>
/* API 31, resolved at runtime for API 30. The NDK takes integer coordinates. */
typedef void (*LivePositionFn)(ASurfaceTransaction *, ASurfaceControl *, int32_t, int32_t);
static LivePositionFn live_position_fn;
static pthread_once_t live_position_once = PTHREAD_ONCE_INIT;
static void live_find_position(void) {
    live_position_fn=(LivePositionFn)dlsym(RTLD_DEFAULT,"ASurfaceTransaction_setPosition");
}
#endif

static inline bool live_rect_equal(ARect a, ARect b) {
    return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;
}

/* setGeometry may compensate for a crop in the layer's origin. Only use
 * position when BOTH frames are uncropped and the rounded scale is stable. */
static inline bool live_translation(ARect old_src, ARect old_dst, ARect src, ARect dst,
                                    int width, int height) {
    return !src.left && !src.top && src.right==width && src.bottom==height &&
           live_rect_equal(old_src,src) &&
           old_dst.right-old_dst.left==dst.right-dst.left &&
           old_dst.bottom-old_dst.top==dst.bottom-dst.top;
}

static inline bool live_position(ASurfaceTransaction *t, ASurfaceControl *layer, ARect dst) {
#ifdef __ANDROID__
    pthread_once(&live_position_once,live_find_position);
    if (!live_position_fn) return false;
    live_position_fn(t,layer,dst.left,dst.top);
    return true;
#else
    (void)t; (void)layer; (void)dst;
    return false;
#endif
}
#endif
