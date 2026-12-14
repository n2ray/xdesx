// SPDX-License-Identifier: GPL-3.0-only
// Xdesx adapter for Moonlight's per-stream RTP video queue (no global connection).
#pragma once
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <arpa/inet.h>
#include <time.h>
#define BE16 htons
#define BE32 htonl
#define LE32(x) (x)
#define U16(x) ((uint16_t)(x))
#define isBefore16(x,y) (U16((x)-(y)) > UINT16_MAX/2)
#define isBefore32(x,y) ((uint32_t)((x)-(y)) > UINT32_MAX/2)
#define LC_ASSERT(x) ((void)0)
#define LC_ASSERT_VT(x) ((void)0)
#define Limelog(...) ((void)0)
#define isReferenceFrameInvalidationEnabled() false
// Xdesx checks for gaps between delivered frame IDs and requests IDR over its control channel.
#define notifyFrameLost(...) ((void)0)
#define connectionSawFrame(...) ((void)0)
#define connectionSendFrameFecStatus(s) ((void)(s))
#define ML_PACKET 1184
#define ML_PAYLOAD (ML_PACKET - 32)
static const struct { int packetSize; } StreamConfig = { ML_PACKET - 16 };
static inline uint64_t PltGetMicroseconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
typedef struct _RTP_VIDEO_STATS {
    uint32_t packetCountVideo;         // total video packets
    uint32_t packetCountFec;           // total packets of type FEC
    uint32_t packetCountFecRecovered;  // a packet was saved
    uint32_t packetCountFecFailed;     // tried to recover but too much was lost
    uint32_t packetCountOOS;           // out-of-sequence packets
    uint32_t packetCountInvalid;       // corrupted packets, etc
    uint32_t packetCountFecInvalid;    // invalid FEC packet
} RTP_VIDEO_STATS, *PRTP_VIDEO_STATS;
#include "RtpVideoQueue.h"
void queueRtpPacket(PRTP_VIDEO_QUEUE queue, PRTPV_QUEUE_ENTRY entry);
