// SPDX-License-Identifier: GPL-3.0-only
#include "rtc.h"
#include <rtc/rtc.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAYLOAD = 96, DELAY_ID = 5, SSRC = 1 };
/* 34 Mbit/s is 3500 packets a second: this keeps half a second of them for the browser to ask for again */
enum { KEPT_PACKETS = 2048 };
/* Faster than any stream, slower than a burst that a router drops: a picture leaves within a few milliseconds */
static const double PACE_BITS = 160e6;

struct XRtc {
    int pc, track;
    atomic_int state;
};

static void on_state(int pc, rtcState state, void *ptr) {
    XRtc *r = ptr;
    (void) pc;
    if (state == RTC_DISCONNECTED || state == RTC_FAILED || state == RTC_CLOSED) atomic_fetch_or(&r->state, XRTC_CLOSED);
}

static void on_open(int track, void *ptr) {
    (void) track;
    atomic_fetch_or(&((XRtc *) ptr)->state, XRTC_OPEN);
}

static void on_key(int track, void *ptr) {
    (void) track;
    atomic_fetch_or(&((XRtc *) ptr)->state, XRTC_KEY);
}

XRtc *xrtc_open(const char *address, bool hevc) {
    static atomic_flag once = ATOMIC_FLAG_INIT;
    if (!atomic_flag_test_and_set(&once)) {
        rtcInitLogger(RTC_LOG_NONE, NULL);
        rtcSetThreadPoolSize(2);
    }
    XRtc *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    rtcConfiguration config = {
        .bindAddress = address,
        .certificateType = RTC_CERTIFICATE_ECDSA,
        .disableAutoNegotiation = true,
        .forceMediaTransport = true,
    };
    r->track = -1;
    r->pc = rtcCreatePeerConnection(&config);
    if (r->pc < 0) { free(r); return NULL; }
    rtcSetUserPointer(r->pc, r);
    rtcSetStateChangeCallback(r->pc, on_state);

    // Playout delay 0: the browser shows a picture when it has it, rather than smoothing the network out
    char media[1024];
    snprintf(media, sizeof media,
        "m=video 9 UDP/TLS/RTP/SAVPF %d\r\n"
        "a=mid:video\r\na=sendonly\r\na=rtcp-mux\r\n"
        "a=rtpmap:%d %s/90000\r\n"
        "a=fmtp:%d %s\r\n"
        "a=rtcp-fb:%d nack\r\na=rtcp-fb:%d nack pli\r\na=rtcp-fb:%d ccm fir\r\n"
        "a=extmap:%d http://www.webrtc.org/experiments/rtp-hdrext/playout-delay\r\n"
        "a=ssrc:%d cname:xdesk\r\na=ssrc:%d msid:xdesk video\r\n",
        PAYLOAD, PAYLOAD, hevc ? "H265" : "H264", PAYLOAD,
        hevc ? "level-id=156;profile-id=1;tier-flag=0;tx-mode=SRST"
             : "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=640034",
        PAYLOAD, PAYLOAD, PAYLOAD, DELAY_ID, SSRC, SSRC);
    r->track = rtcAddTrack(r->pc, media);
    rtcPacketizerInit packets = {
        .ssrc = SSRC, .cname = "xdesk", .payloadType = PAYLOAD, .clockRate = 90000,
        .nalSeparator = RTC_NAL_SEPARATOR_START_SEQUENCE, .playoutDelayId = DELAY_ID,
    };
    if (r->track < 0
        || (hevc ? rtcSetH265Packetizer(r->track, &packets) : rtcSetH264Packetizer(r->track, &packets)) < 0
        || rtcChainRtcpSrReporter(r->track) < 0
        || rtcChainRtcpNackResponder(r->track, KEPT_PACKETS) < 0
        || rtcChainPliHandler(r->track, on_key) < 0
        || rtcChainPacingHandler(r->track, PACE_BITS, 1) < 0) {
        xrtc_close(r);
        return NULL;
    }
    rtcSetUserPointer(r->track, r);
    rtcSetOpenCallback(r->track, on_open);
    if (rtcSetLocalDescription(r->pc, "offer") < 0) { xrtc_close(r); return NULL; }
    return r;
}

int xrtc_offer(XRtc *r, char *sdp, int size) {
    // Without servers to ask, the one candidate is there at once
    int n = rtcGetLocalDescription(r->pc, sdp, size);
    return n > 0 && strstr(sdp, "a=candidate") ? n - 1 : -1;
}

bool xrtc_answer(XRtc *r, const char *sdp) {
    return rtcSetRemoteDescription(r->pc, sdp, "answer") >= 0;
}

int xrtc_state(XRtc *r) { return atomic_fetch_and(&r->state, ~XRTC_KEY); }

bool xrtc_send(XRtc *r, const void *data, int size, uint32_t clock) {
    return rtcSetTrackRtpTimestamp(r->track, clock) >= 0 && rtcSendMessage(r->track, data, size) >= 0;
}

void xrtc_close(XRtc *r) {
    if (r->track >= 0) rtcDeleteTrack(r->track);
    rtcDeletePeerConnection(r->pc);   // waits for the callbacks, which use r
    free(r);
}
