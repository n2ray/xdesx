#ifndef XDESX_LIVE_PLACEMENT_H
#define XDESX_LIVE_PLACEMENT_H

#include <stdint.h>
#include <stdbool.h>

/* Both the pointer and window layers use the same pixel edges as the input
 * viewport. Clip in desktop coordinates before scaling to preserve seams. */
static inline int live_edge(int edge, int output, int desktop) {
    return (int)(((int64_t)edge * output + desktop / 2) / desktop);
}

static inline bool live_placement(int x, int y, int w, int h, int desktop_w, int desktop_h,
                                  int left, int top, int width, int height, ARect *src, ARect *dst) {
    if (desktop_w <= 0 || desktop_h <= 0 || width <= 0 || height <= 0 || w <= 0 || h <= 0 ||
        x <= -w || y <= -h || x >= desktop_w || y >= desktop_h) return false;
    int l = x < 0 ? 0 : x, r = x + w, t = y < 0 ? 0 : y, b = y + h;
    if (r > desktop_w) r = desktop_w;
    if (b > desktop_h) b = desktop_h;
    src->left = l - x;
    src->right = r - x;
    src->top = t - y;
    src->bottom = b - y;
    dst->left = left + live_edge(l, width, desktop_w);
    dst->right = left + live_edge(r, width, desktop_w);
    dst->top = top + live_edge(t, height, desktop_h);
    dst->bottom = top + live_edge(b, height, desktop_h);
    /* A visible sliver can round to zero pixels when downscaled. Keep the
     * pixel containing its leading edge so one layer cannot invalidate the
     * entire transaction. Leave ordinary shared edges rounded as before. */
    if (dst->left == dst->right) {
        dst->left = left + (int)((int64_t)l * width / desktop_w);
        dst->right = dst->left + 1;
    }
    if (dst->top == dst->bottom) {
        dst->top = top + (int)((int64_t)t * height / desktop_h);
        dst->bottom = dst->top + 1;
    }
    return dst->left < dst->right && dst->top < dst->bottom;
}
#endif
