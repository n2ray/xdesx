// SPDX-License-Identifier: GPL-3.0-only
#include "rtc.h"
#include <jni.h>
#define FN(name) Java_io_github_n2ray_xdesx_webrtc_WebRtcVideo_##name

JNIEXPORT jlong JNICALL FN(open0)(JNIEnv *env, jclass c, jstring address, jboolean hevc) {
    const char *a = (*env)->GetStringUTFChars(env, address, NULL);
    if (!a) return 0;
    XRtc *r = xrtc_open(a, hevc);
    (*env)->ReleaseStringUTFChars(env, address, a);
    return (jlong) r;
}
JNIEXPORT jstring JNICALL FN(offer0)(JNIEnv *env, jclass c, jlong r) {
    char sdp[16384];
    return xrtc_offer((XRtc *) r, sdp, sizeof sdp) > 0 ? (*env)->NewStringUTF(env, sdp) : NULL;
}
JNIEXPORT jboolean JNICALL FN(answer0)(JNIEnv *env, jclass c, jlong r, jstring sdp) {
    const char *s = (*env)->GetStringUTFChars(env, sdp, NULL);
    if (!s) return JNI_FALSE;
    jboolean ok = xrtc_answer((XRtc *) r, s);
    (*env)->ReleaseStringUTFChars(env, sdp, s);
    return ok;
}
JNIEXPORT jint JNICALL FN(state0)(JNIEnv *env, jclass c, jlong r) { return xrtc_state((XRtc *) r); }
JNIEXPORT jboolean JNICALL FN(send0)(JNIEnv *env, jclass c, jlong r, jobject buffer, jint offset, jint size, jint clock) {
    char *data = (*env)->GetDirectBufferAddress(env, buffer);
    if (!data || offset < 0 || size <= 0 || (jlong) offset + size > (*env)->GetDirectBufferCapacity(env, buffer)) return JNI_FALSE;
    return xrtc_send((XRtc *) r, data + offset, size, (uint32_t) clock);
}
JNIEXPORT void JNICALL FN(close0)(JNIEnv *env, jclass c, jlong r) { xrtc_close((XRtc *) r); }
