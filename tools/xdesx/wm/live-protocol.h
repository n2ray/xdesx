#ifndef XDESX_LIVE_PROTOCOL_H
#define XDESX_LIVE_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>

/* Local, same ABI, same UID only. After the menu line, the receiver sends
 * LIVE_READY. Frames carry a v2 prefix and an optional v3 suffix. For each LIVE_NEW in
 * stacking order the receiver then sends LIVE_READY before EACH of its two
 * handles. No writes may follow the handles until LIVE_DONE. The transaction
 * consumes the whole stack; absent entries are retired. LIVE_DONE guarantees
 * that each replaced input is safe to reuse. The GPU compositor owns its
 * private output buffers independently. */
#define LIVE_REQUEST "wm-live-v2\n"
#define LIVE_REQUEST_V3 "wm-live-v3\n"
/* The v2 prefix stays byte-for-byte identical. The count high bit announces
 * the v3 suffix. Only send it after the controller accepted the v3 request.
 * A LIVE_ACQUIRE suffix is immediately followed by one SCM_RIGHTS byte,
 * before any handle handshakes. A single sync_file covers all content. */
#define LIVE_EXTENDED UINT32_C(0x80000000)
enum {
    /* Decorations consume a layer too. The byte limit applies to the whole
     * visible stack, not to each application or each of its buffers. */
    LIVE_READY = 0x71, LIVE_DONE = 0x72, LIVE_MAX = 24, LIVE_SLOTS = 2,
    /* Local compositor storage only. The wire still exchanges two slots per input. */
    GPU_OUTPUT_SLOTS = 3,
    /* OPAQUE: every pixel of the item is solid. Android may skip blending it
     * and drop whatever it covers. */
    LIVE_NEW = 1, LIVE_CONTENT = 2, LIVE_OPAQUE = 4, LIVE_LIMIT = 8192,
    LIVE_ACQUIRE = 1, LIVE_TRACE = 2, LIVE_DIRECT = 4, LIVE_MOTION = 8, LIVE_TRACE_LIMIT = 6000,
    LIVE_BYTES = 192 * 1024 * 1024
};
typedef struct {
    uint32_t id; /* unique nonzero pixmap generation, not XID */
    int32_t x, y;
    uint32_t width, height, flags, slot;
} LiveItem;
typedef struct {
    uint32_t seq, flags, trace_id;
    uint32_t xid[LIVE_MAX]; /* generation-tagged proxy token, zero for regular layers */
} LiveExtra;
typedef struct {
    uint32_t width, height, count; /* desktop size in X11 pixels */
    LiveItem items[LIVE_MAX]; /* bottom to top, NEW also has CONTENT, slot 0 */
    LiveExtra extra;
} LiveFrame;
#define LIVE_V2_SIZE offsetof(LiveFrame,extra)
_Static_assert(LIVE_V2_SIZE == 12 + 28 * LIVE_MAX, "v2 live frame ABI");
_Static_assert(sizeof(LiveFrame) == LIVE_V2_SIZE + 12 + 4 * LIVE_MAX, "v3 live frame ABI");
#endif
