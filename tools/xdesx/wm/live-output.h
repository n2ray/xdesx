#ifndef XDESX_LIVE_OUTPUT_H
#define XDESX_LIVE_OUTPUT_H

#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrender.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct LiveOutput LiveOutput;
typedef struct {
    uint32_t id;      /* Unique to this pixmap lifetime, including resize/remap. */
    uint64_t version; /* Content or shape change, independent of geometry. */
    Picture picture;
    XserverRegion shape;
    int border, x, y, width, height;
} LiveSource;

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
