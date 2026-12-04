#include <android/hardware_buffer_jni.h>
#include <dlfcn.h>
#include <jni.h>
#include <stdint.h>

JNIEXPORT jint JNICALL Java_com_termux_x11_AndroidFrameProbe_send(JNIEnv *env, jclass type, jobject buffer, jint fd) {
    AHardwareBuffer *native = AHardwareBuffer_fromHardwareBuffer(env, buffer);
    return native ? AHardwareBuffer_sendHandleToUnixSocket(native, fd) : -1;
}

JNIEXPORT jint JNICALL Java_com_termux_x11_XdesxWindow_sendBuffer(JNIEnv *env, jclass type, jobject buffer, jint fd) {
    return Java_com_termux_x11_AndroidFrameProbe_send(env, type, buffer, fd);
}

// The buffer's system-wide id (AHardwareBuffer_getId, Android 12), 0 when it can not be had
JNIEXPORT jlong JNICALL Java_com_termux_x11_XdesxWindow_bufferId(JNIEnv *env, jclass type, jobject buffer) {
    static int (*getId)(const AHardwareBuffer *, uint64_t *);
    static int looked;
    if (!looked) {
        getId = (int (*)(const AHardwareBuffer *, uint64_t *)) dlsym(RTLD_DEFAULT, "AHardwareBuffer_getId");
        looked = 1;
    }
    AHardwareBuffer *native = AHardwareBuffer_fromHardwareBuffer(env, buffer);
    uint64_t id = 0;
    return native && getId && !getId(native, &id) ? (jlong) id : 0;
}

JNIEXPORT jint JNICALL Java_com_termux_x11_CmdEntryPoint_sendXdesxBuffer(JNIEnv *env, jclass type, jobject buffer, jint fd) {
    return Java_com_termux_x11_AndroidFrameProbe_send(env, type, buffer, fd);
}
