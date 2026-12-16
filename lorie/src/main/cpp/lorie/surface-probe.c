/* A bounded SurfaceControl trial. It only receives off-screen test patterns,
 * never the desktop framebuffer. All waits run on a dedicated worker. */
#include "surface-receipt.h"
#ifdef __ANDROID__
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#endif
#include <stdint.h>
#include <sys/socket.h>
#include <sys/time.h>

static void presented(void *cookie, ASurfaceTransactionStats *stats) {
    Receipt *r = cookie;
    ASurfaceControl **layers = NULL;
    size_t count = 0;
    ASurfaceTransactionStats_getASurfaceControls(stats, &layers, &count);
    bool valid = layers && count == XD_LAYERS;
    if (valid) {
        for (size_t i = 0; i < count; ++i)
            r->fences[i] = ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, layers[i]);
    }
    if (layers) ASurfaceTransactionStats_releaseASurfaceControls(layers);
    handoff(r, valid);
}

static bool submit(ASurfaceTransaction *t) {
    Receipt *r = new_receipt();
    if (r) ASurfaceTransaction_setOnComplete(t, r, presented);
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    return r && await_release(r, 1200);
}

static bool reply(int fd, uint8_t byte) {
    return send(fd, &byte, 1, MSG_NOSIGNAL) == 1;
}

static bool receive_buffers(int fd, AHardwareBuffer *buffers[XD_SLOTS][XD_LAYERS]) {
    if (!reply(fd, XD_READY)) return false;
    for (int slot = 0; slot < XD_SLOTS; ++slot) {
        for (int i = 0; i < XD_LAYERS; ++i) {
            AHardwareBuffer **b = &buffers[slot][i];
            if (AHardwareBuffer_recvHandleFromUnixSocket(fd, b) || !*b) return false;
            AHardwareBuffer_Desc desc;
            AHardwareBuffer_describe(*b, &desc);
            if (desc.width != XD_WIDTH || desc.height != XD_HEIGHT || desc.layers != 1 ||
                desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
                !(desc.usage & AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE) ||
                !(desc.usage & AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY) || !reply(fd, XD_READY))
                return false;
        }
    }
    return true;
}

/* Place the two windows near the upper left, away from the settings card.
 * The moving window crosses the fixed one, beneath a translucent popup. */
static ARect bounds(int w, int h, int layer, int frame) {
    int width = w / 6;
    if (width > h / 4) width = h / 4;
    int height = width * XD_HEIGHT / XD_WIDTH;
    int phase = frame < XD_FRAMES / 2 ? frame : XD_FRAMES - 1 - frame;
    int x = w / 24, y = h / 9;
    if (layer == 1) {
        x += width * (phase + 6) / 32;
        y += height / 3;
    } else if (layer == 2) {
        x += width / 2;
        y += height / 2;
        width = width * 3 / 4;
        height /= 2;
    }
    return (ARect){x, y, x + width, y + height};
}

static bool run_probe(ANativeWindow *win, int fd) {
    ASurfaceControl *layer[XD_LAYERS] = {0};
    AHardwareBuffer *buffers[XD_SLOTS][XD_LAYERS] = {0};
    static const char *names[] = {"xdesx test A", "xdesx test B", "xdesx test popup"};
    const struct timeval timeout = {.tv_sec = 2};
    const int w = ANativeWindow_getWidth(win), h = ANativeWindow_getHeight(win);
    if (w < 160 || h < 96 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) return false;
    int frame = 0;
    bool ok = false;
    if (!receive_buffers(fd, buffers)) goto end;
    ASurfaceTransaction *remove = ASurfaceTransaction_create();
    if (!remove) goto end;
    for (int i = 0; i < XD_LAYERS; ++i) {
        layer[i] = ASurfaceControl_createFromWindow(win, names[i]);
        if (!layer[i]) goto detach;
        ASurfaceTransaction_setVisibility(remove, layer[i], ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        ASurfaceTransaction_reparent(remove, layer[i], NULL);
    }
    for (; frame < XD_FRAMES; ++frame) {
        uint8_t sequence;
        if (recv(fd, &sequence, 1, 0) != 1 || sequence != frame ||
            ANativeWindow_getWidth(win) != w || ANativeWindow_getHeight(win) != h) goto detach;
        ASurfaceTransaction *t = ASurfaceTransaction_create();
        if (!t) goto detach;
        const ARect source = {0, 0, XD_WIDTH, XD_HEIGHT};
        for (int i = 0; i < XD_LAYERS; ++i) {
            ARect dest = bounds(w, h, i, frame);
            ASurfaceTransaction_setZOrder(t, layer[i], i + 1);
            ASurfaceTransaction_setGeometry(t, layer[i], &source, &dest, 0);
            ASurfaceTransaction_setVisibility(t, layer[i], ASURFACE_TRANSACTION_VISIBILITY_SHOW);
            // The producer waited for XD3_FENCE before sending this frame.
            ASurfaceTransaction_setBuffer(t, layer[i], buffers[frame % XD_SLOTS][i], -1);
        }
        if (!submit(t)) goto detach;
        // Limit the animation rate for visual inspection, including on 120 Hz panels.
        usleep(20000);
        if (frame + 1 < XD_FRAMES && !reply(fd, sequence)) goto detach;
    }
    ok = true;
detach:
    // Reparent explicitly, even after an import, callback or output failure.
    if (!submit(remove)) ok = false;
    for (int i = 0; i < XD_LAYERS; ++i)
        if (layer[i]) ASurfaceControl_release(layer[i]);
end:
    for (int slot = 0; slot < XD_SLOTS; ++slot)
        for (int i = 0; i < XD_LAYERS; ++i)
            if (buffers[slot][i]) AHardwareBuffer_release(buffers[slot][i]);
    if (ok) ok = reply(fd, XD_FRAMES - 1);
    __android_log_print(ANDROID_LOG_INFO, "XDesX", "Surface probe %s at frame %d/%d",
                        ok ? "complete" : "aborted", frame, XD_FRAMES);
    return ok;
}

#ifdef __ANDROID__
JNIEXPORT jboolean JNICALL Java_com_termux_x11_SurfaceProbe_present(
        JNIEnv *env, jclass type, jobject surface, jint fd) {
    (void)type;
    ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
    if (!win) return JNI_FALSE;
    bool ok = run_probe(win, fd);
    ANativeWindow_release(win);
    return ok ? JNI_TRUE : JNI_FALSE;
}
#endif
