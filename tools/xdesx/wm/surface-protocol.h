#ifndef XDESX_SURFACE_PROTOCOL_H
#define XDESX_SURFACE_PROTOCOL_H

/* One same-UID XDESK_MENU stream, no listener of its own. The client sends
 * the request line, then waits for READY. Each AHB in [slot][layer] order
 * also needs READY. From then on frame n uses slot n%2. Echoing n permits
 * the client to write the OTHER slot, never the one still being displayed. */
#define XD_REQUEST "wm-surface-v1\n"
enum {
    XD_READY = 0x7e, XD_LAYERS = 3, XD_SLOTS = 2,
    XD_WIDTH = 160, XD_HEIGHT = 96, XD_FRAMES = 60,
};
#endif
