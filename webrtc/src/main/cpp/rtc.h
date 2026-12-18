/* One picture to one browser over WebRTC: this side offers, sends video and takes nothing but what RTCP asks for. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct XRtc XRtc;

enum { XRTC_OPEN = 1, XRTC_CLOSED = 2, XRTC_KEY = 4 };

/* address: the only local address it uses, the one the browser already reached. NULL on failure. */
XRtc *xrtc_open(const char *address, bool hevc);
/* The offer with its candidate; its length, or -1 */
int xrtc_offer(XRtc *r, char *sdp, int size);
bool xrtc_answer(XRtc *r, const char *sdp);
/* XRTC_OPEN and XRTC_CLOSED as they are, XRTC_KEY once for each time the browser asked */
int xrtc_state(XRtc *r);
/* An Annex B access unit. clock: its time in 1/90000 s. False when it was not sent. */
bool xrtc_send(XRtc *r, const void *data, int size, uint32_t clock);
void xrtc_close(XRtc *r);
