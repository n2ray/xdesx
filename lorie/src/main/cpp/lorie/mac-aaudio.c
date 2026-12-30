// SPDX-License-Identifier: GPL-3.0-only
// JNI calls are confined to the PCM writer. The callback never enters the VM.
#include "mac-ring.h"
#include <stdlib.h>
#include <aaudio/AAudio.h>
#include <jni.h>
#include <stdint.h>
#include <time.h>

#define JNI(name) Java_com_termux_x11_screenshare_MacNativeAudio_##name
typedef struct { AAudioStream *stream; MacRing ring; } Output;
#define OWNER ((Output *)(intptr_t)handle)
#define STREAM (OWNER->stream)

static aaudio_data_callback_result_t audio(AAudioStream *stream,void *user,void *data,int32_t frames) {
    (void)stream;
    if (frames<=0) return AAUDIO_CALLBACK_RESULT_STOP;
    mac_pull(&((Output *)user)->ring,data,(unsigned)frames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void error(AAudioStream *stream,void *user,aaudio_result_t result) {
    (void)stream;
    atomic_store(&((Output *)user)->ring.failed,result);
}

JNIEXPORT jlong JNICALL JNI(open)(JNIEnv *env, jclass type) {
    (void)env; (void)type;
    AAudioStreamBuilder *builder = NULL;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return 0;
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
    AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MOVIE);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSampleRate(builder, 48000);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    Output *out=calloc(1,sizeof(*out));
    if (!out) { AAudioStreamBuilder_delete(builder); return 0; }
    mac_ring_init(&out->ring,960);
    AAudioStreamBuilder_setDataCallback(builder,audio,out);
    AAudioStreamBuilder_setErrorCallback(builder,error,out);
    AAudioStream *s = NULL;
    aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &s);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK || !s) { free(out); return 0; }
    int32_t burst = AAudioStream_getFramesPerBurst(s);
    if (AAudioStream_getFormat(s) != AAUDIO_FORMAT_PCM_I16 ||
        AAudioStream_getSampleRate(s) != 48000 || AAudioStream_getChannelCount(s) != 2 ||
        AAudioStream_getPerformanceMode(s) != AAUDIO_PERFORMANCE_MODE_LOW_LATENCY ||
        burst <= 0 || burst > 960 || AAudioStream_setBufferSizeInFrames(s, 2 * burst) <= 0) {
        AAudioStream_close(s);
        free(out);
        return 0;
    }
    out->stream=s;
    out->ring.limit=burst<=240 || burst>480 ? (unsigned)(2*burst) : 960u;
    return (jlong)(intptr_t)out;
}
JNIEXPORT jint JNICALL JNI(writeFrames)(JNIEnv *env, jclass type, jlong handle,
                                         jobject data, jint offset, jint bytes) {
    (void)type;
    uint8_t *base = (*env)->GetDirectBufferAddress(env, data);
    jlong size = (*env)->GetDirectBufferCapacity(env, data);
    if (!base || offset < 0 || bytes <= 0 || ((offset | bytes) & 3) || offset > size - bytes)
        return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
    int e=atomic_load(&OWNER->ring.failed);
    if (e<0) return e;
    return (jint)mac_push(&OWNER->ring,base+offset,(unsigned)bytes/4);
}
JNIEXPORT jint JNICALL JNI(start)(JNIEnv *env, jclass type, jlong handle) {
    (void)env; (void)type;
    return AAudioStream_requestStart(STREAM);
}
JNIEXPORT jint JNICALL JNI(metric)(JNIEnv *env, jclass type, jlong handle, jint what) {
    (void)env; (void)type;
    if (what == 0) return AAudioStream_getFramesPerBurst(STREAM);
    if (what == 1) return AAudioStream_getBufferSizeInFrames(STREAM);
    if (what == 2) return AAudioStream_getXRunCount(STREAM);
    if (what == 3) return (jint)atomic_load(&OWNER->ring.shortages);
    if (what == 4) return (jint)atomic_load(&OWNER->ring.calls);
    return (jint)atomic_load(&OWNER->ring.padding);
}
JNIEXPORT jboolean JNICALL JNI(timestamp)(JNIEnv *env, jclass type, jlong handle, jlongArray out) {
    (void)type;
    int64_t frame, ns;
    if (AAudioStream_getTimestamp(STREAM, CLOCK_MONOTONIC, &frame, &ns) != AAUDIO_OK)
        return JNI_FALSE;
    // Hardware counts inserted silence. Project the next PCM frame using
    // all padding already scheduled, even when the timestamp is older.
    jlong values[2] = { frame - (int64_t)atomic_load(&OWNER->ring.padding), ns };
    (*env)->SetLongArrayRegion(env, out, 0, 2, values);
    return JNI_TRUE;
}
JNIEXPORT void JNICALL JNI(release)(JNIEnv *env, jclass type, jlong handle) {
    (void)env; (void)type;
    AAudioStream_requestStop(STREAM);
    AAudioStream_close(STREAM);
    free(OWNER);
}

// Only the producer reads and writes limit. The hardware callback uses
// the fixed ring size. Called only on streams with bursts of at most 240.
JNIEXPORT void JNICALL JNI(restoreLead)(JNIEnv *env, jclass type, jlong handle) {
    (void)env; (void)type;
    if (handle) OWNER->ring.limit=960u;
}
