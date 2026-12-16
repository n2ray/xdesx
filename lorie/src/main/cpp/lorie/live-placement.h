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
    if (desktop_w <= 0 || desktop_h <= 0 || w <= 0 || h <= 0 ||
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
    return dst->left < dst->right && dst->top < dst->bottom;
}
#endif
