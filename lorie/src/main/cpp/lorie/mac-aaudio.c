// SPDX-License-Identifier: GPL-3.0-only
// Only the owning PCM writer calls these methods, including close.
#include <aaudio/AAudio.h>
#include <jni.h>
#include <stdint.h>
#include <time.h>

#define JNI(name) Java_com_termux_x11_screenshare_MacNativeAudio_##name
#define STREAM ((AAudioStream *)(intptr_t)handle)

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
    AAudioStream *s = NULL;
    aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &s);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK || !s) return 0;
    int32_t burst = AAudioStream_getFramesPerBurst(s);
    if (AAudioStream_getFormat(s) != AAUDIO_FORMAT_PCM_I16 ||
        AAudioStream_getSampleRate(s) != 48000 || AAudioStream_getChannelCount(s) != 2 ||
        AAudioStream_getPerformanceMode(s) != AAUDIO_PERFORMANCE_MODE_LOW_LATENCY ||
        burst <= 0 || burst > 960 || AAudioStream_setBufferSizeInFrames(s, 2 * burst) <= 0) {
        AAudioStream_close(s);
        return 0;
    }
    return (jlong)(intptr_t)s;
}
JNIEXPORT jint JNICALL JNI(writeFrames)(JNIEnv *env, jclass type, jlong handle,
                                         jobject data, jint offset, jint bytes) {
    (void)type;
    uint8_t *base = (*env)->GetDirectBufferAddress(env, data);
    jlong size = (*env)->GetDirectBufferCapacity(env, data);
    if (!base || offset < 0 || bytes <= 0 || ((offset | bytes) & 3) || offset > size - bytes)
        return AAUDIO_ERROR_ILLEGAL_ARGUMENT;
    return AAudioStream_write(STREAM, base + offset, bytes / 4, 5000000);
}
JNIEXPORT jint JNICALL JNI(start)(JNIEnv *env, jclass type, jlong handle) {
    (void)env; (void)type;
    return AAudioStream_requestStart(STREAM);
}
JNIEXPORT jint JNICALL JNI(metric)(JNIEnv *env, jclass type, jlong handle, jint what) {
    (void)env; (void)type;
    if (what == 0) return AAudioStream_getFramesPerBurst(STREAM);
    if (what == 1) return AAudioStream_getBufferSizeInFrames(STREAM);
    return AAudioStream_getXRunCount(STREAM);
}
JNIEXPORT jboolean JNICALL JNI(timestamp)(JNIEnv *env, jclass type, jlong handle, jlongArray out) {
    (void)type;
    int64_t frame, ns;
    if (AAudioStream_getTimestamp(STREAM, CLOCK_MONOTONIC, &frame, &ns) != AAUDIO_OK)
        return JNI_FALSE;
    jlong values[2] = { frame, ns };
    (*env)->SetLongArrayRegion(env, out, 0, 2, values);
    return JNI_TRUE;
}
JNIEXPORT void JNICALL JNI(release)(JNIEnv *env, jclass type, jlong handle) {
    (void)env; (void)type;
    AAudioStream_requestStop(STREAM);
    AAudioStream_close(STREAM);
}
