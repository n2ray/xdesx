#ifndef XDESX_LIVE_PROTOCOL_H
#define XDESX_LIVE_PROTOCOL_H
#include <stdint.h>

/* Local, same ABI, same UID only. After the menu line, the receiver sends
 * LIVE_READY. Each frame is one fixed-size LiveFrame. For each LIVE_NEW in
 * stacking order the receiver then sends LIVE_READY before EACH of its two
 * handles. No writes may follow the handles until LIVE_DONE. The transaction
 * consumes the whole stack; absent entries are retired. LIVE_DONE guarantees
 * that every replaced buffer's release fence has signalled. */
#define LIVE_REQUEST "wm-live-v2\n"
enum {
    /* Decorations consume a layer too. The byte limit applies to the whole
     * visible stack, not to each application or each of its buffers. */
    LIVE_READY = 0x71, LIVE_DONE = 0x72, LIVE_MAX = 24, LIVE_SLOTS = 2,
    LIVE_NEW = 1, LIVE_CONTENT = 2, LIVE_LIMIT = 8192,
    LIVE_BYTES = 192 * 1024 * 1024
};
typedef struct {
    uint32_t id; /* unique nonzero pixmap generation, not XID */
    int32_t x, y;
    uint32_t width, height, flags, slot;
} LiveItem;
typedef struct {
    uint32_t width, height, count; /* desktop size in X11 pixels */
    LiveItem items[LIVE_MAX]; /* bottom to top, NEW also has CONTENT, slot 0 */
} LiveFrame;
_Static_assert(sizeof(LiveFrame) == 12 + 28 * LIVE_MAX, "live frame ABI");
#endif
