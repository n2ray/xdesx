// SPDX-License-Identifier: GPL-3.0-only
// One native queue per verified socket. Only the UDP consumer calls these methods.
#include "Limelight-internal.h"
#include <jni.h>
#include <opus.h>

#define JNI(name) Java_io_github_rasulnurmamedow_moonlighthost_Moonlight_##name
typedef struct {
    RTP_VIDEO_QUEUE queue;
    size_t used;
    uint8_t bytes[4 * 255 * ML_PAYLOAD];
} Receiver;

void queueRtpPacket(PRTP_VIDEO_QUEUE q, PRTPV_QUEUE_ENTRY entry) {
    Receiver* r = (Receiver*)q;
    if (r->used <= sizeof(r->bytes) - ML_PAYLOAD) {
        memcpy(r->bytes + r->used, (uint8_t*)entry->packet + 32, ML_PAYLOAD);
        r->used += ML_PAYLOAD;
    } else r->used = SIZE_MAX;
    free(entry->packet);
}

JNIEXPORT jlong JNICALL JNI(openQueue)(JNIEnv* env, jclass cls) {
    Receiver* r = calloc(1, sizeof(*r));
    if (r) RtpvInitializeQueue(&r->queue);
    return (jlong)(intptr_t)r;
}

JNIEXPORT void JNICALL JNI(closeQueue)(JNIEnv* env, jclass cls, jlong ptr) {
    Receiver* r = (Receiver*)(intptr_t)ptr;
    if (!r) return;
    RtpvCleanupQueue(&r->queue);
    free(r);
}

// The 16-byte per-offer cookie has already been checked. The NV fields are
// little endian on every supported Android ABI. Reject inconsistent shard maps
// before passing a packet to the upstream queue, whose assertions are debug-only.
JNIEXPORT jint JNICALL JNI(push)(JNIEnv* env, jclass cls, jlong ptr, jbyteArray src, jbyteArray dst) {
    Receiver* r = (Receiver*)(intptr_t)ptr;
    if (!r || (*env)->GetArrayLength(env,src) < 16 + ML_PACKET) return 0;
    RTP_VIDEO_QUEUE* q = &r->queue;
    uint8_t* mem = malloc(ML_PACKET + sizeof(RTPV_QUEUE_ENTRY));
    if (!mem) return 0;
    (*env)->GetByteArrayRegion(env,src,16,ML_PACKET,(jbyte*)mem);
    RTP_PACKET* p = (RTP_PACKET*)mem;
    NV_VIDEO_PACKET* nv = (NV_VIDEO_PACKET*)(mem + 16);
    p->sequenceNumber = ntohs(p->sequenceNumber);
    p->timestamp = ntohl(p->timestamp);
    unsigned count = nv->fecInfo >> 22, index = (nv->fecInfo >> 12) & 1023;
    unsigned pct = (nv->fecInfo >> 4) & 255, parity = (count*pct+99)/100;
    unsigned block = (nv->multiFecBlocks >> 4) & 3, last = nv->multiFecBlocks >> 6;
    if (p->header != 0x90 || p->packetType != 0 || count == 0 || count+parity > 255 ||
        (pct != 20 && pct != 0) || index >= count+parity || block > last ||
        (nv->multiFecBlocks & 15) || (nv->fecInfo & 15)) goto reject;
    if (q->currentFrameNumber == nv->frameIndex) {
        if ((q->pendingFecBlockList.count || q->completedFecBlockList.count) &&
            last != q->multiFecLastBlockNumber) goto reject;
        if (q->pendingFecBlockList.count && block == q->multiFecCurrentBlockNumber &&
            (count != q->bufferDataPackets || pct != q->fecPercentage ||
             U16(p->sequenceNumber-index) != q->bufferLowestSequenceNumber)) goto reject;
    }
    r->used = 0;
    if (RtpvAddPacket(q,p,ML_PACKET,(PRTPV_QUEUE_ENTRY)(mem+ML_PACKET)) != RTPF_RET_QUEUED)
        goto reject;
    // The queue now owns mem, even if it submitted (and freed) the entire frame.
    if (!r->used || r->used > sizeof(r->bytes)) return 1;
    unsigned tail = r->bytes[4] | (r->bytes[5] << 8);
    if (!tail || tail > ML_PAYLOAD || r->bytes[0] != 1 ||
        (r->bytes[3] != 1 && r->bytes[3] != 2)) return 1;
    size_t n = r->used - ML_PAYLOAD + tail;
    if (n < 16 + 24 || n > (size_t)(*env)->GetArrayLength(env,dst)) return 1;
    (*env)->SetByteArrayRegion(env,dst,0,(jsize)n,(jbyte*)r->bytes);
    return (jint)n;
reject:
    free(mem);
    return 0;
}

JNIEXPORT jint JNICALL JNI(repaired)(JNIEnv* env, jclass cls, jlong ptr) {
    Receiver* r = (Receiver*)(intptr_t)ptr;
    return r ? atomic_load(&r->queue.stats.packetCountFecRecovered) : 0;
}

JNIEXPORT jlong JNICALL JNI(openAudio)(JNIEnv* env, jclass cls) {
    int err;
    OpusDecoder* d = opus_decoder_create(48000, 2, &err);
    return (jlong)(intptr_t)d;
}
JNIEXPORT void JNICALL JNI(closeAudio)(JNIEnv* env, jclass cls, jlong ptr) {
    if (ptr) opus_decoder_destroy((OpusDecoder*)(intptr_t)ptr);
}
JNIEXPORT jboolean JNICALL JNI(decode)(JNIEnv* env, jclass cls, jlong ptr, jbyteArray data, jint len, jbyteArray pcm) {
    unsigned char packet[1275];
    opus_int16 samples[480];
    if (!ptr || len < 1 || len > 1275 || (*env)->GetArrayLength(env,data) < len ||
        (*env)->GetArrayLength(env,pcm) < sizeof(samples)) return JNI_FALSE;
    (*env)->GetByteArrayRegion(env,data,0,len,(jbyte*)packet);
    if (opus_decode((OpusDecoder*)(intptr_t)ptr,packet,len,samples,240,0) != 240) return JNI_FALSE;
    (*env)->SetByteArrayRegion(env,pcm,0,sizeof(samples),(jbyte*)samples);
    return JNI_TRUE;
}
