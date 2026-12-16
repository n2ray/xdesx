/* A complete stack per message. Slots belong to a pixmap generation, not
 * to a global frame number: an untouched window can stay on screen forever. */
#include "surface-receipt.h"
#include "../../../../../tools/xdesx/wm/live-protocol.h"
#ifdef __ANDROID__
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#endif
#include <stdio.h>
#include <sys/socket.h>
#include <sys/time.h>

typedef struct {
    LiveItem item;
    ASurfaceControl *layer;
    AHardwareBuffer *buffers[LIVE_SLOTS];
    unsigned z;
} Child;

/* An entire stack can be replaced in one atomic transaction. Keep the old
 * generations until the new ones are installed, including on partial import. */
enum { CAPACITY = 2 * LIVE_MAX };
typedef struct {
    Child pool[CAPACITY];
    int surface_w, surface_h;
    int left, top, width, height;
    uint32_t desktop_w, desktop_h;
    unsigned frames, copies, imports;
} Scene;

static void completed(void *cookie, ASurfaceTransactionStats *stats) {
    Receipt *r = cookie;
    ASurfaceControl **layers = NULL;
    size_t count = 0;
    ASurfaceTransactionStats_getASurfaceControls(stats, &layers, &count);
    bool valid = layers && count == r->count;
    if (valid) {
        for (size_t i = 0; i < count; ++i)
            r->fences[i] = ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, layers[i]);
    }
    if (layers) ASurfaceTransactionStats_releaseASurfaceControls(layers);
    handoff(r, valid);
}

/* No completion callback runs on the render thread or references a Scene.
 * A missing callback or a stalled fence terminates this connection without
 * authorising further writes to the pair that was just displayed. */
static bool submit(ASurfaceTransaction *t, unsigned changed) {
    Receipt *r = NULL;
    if (changed) {
        r = new_receipt_for(changed);
        if (r) ASurfaceTransaction_setOnComplete(t, r, completed);
        ASurfaceTransaction_apply(t);
    }
    ASurfaceTransaction_delete(t);
    return !changed || (r && await_release(r, 1200));
}

static bool reply(int fd, uint8_t value) {
    return send(fd, &value, 1, MSG_NOSIGNAL) == 1;
}

static int find(const Scene *s, uint32_t id) {
    for (int i = 0; i < CAPACITY; ++i)
        if (s->pool[i].item.id == id) return i;
    return -1;
}

static bool valid_frame(const Scene *s, const LiveFrame *f) {
    if (f->count > LIVE_MAX || !f->width || !f->height ||
        f->width > LIVE_LIMIT || f->height > LIVE_LIMIT) return false;
    /* The view admits a full, unrotated output only. Permit the rounding
     * used by scaled X modes but do not stretch into a mismatched viewport. */
    int64_t w = (int64_t)s->width * f->height, h = (int64_t)s->height * f->width;
    if (llabs(w - h) * 20 > h) return false;
    uint64_t bytes = 0;
    for (unsigned i = 0; i < f->count; ++i) {
        const LiveItem *p = &f->items[i];
        if (!p->id || !p->width || !p->height ||
            p->width > LIVE_LIMIT || p->height > LIVE_LIMIT ||
            p->x <= -(int)p->width || p->x >= (int)f->width ||
            p->y <= -(int)p->height || p->y >= (int)f->height ||
            (p->flags & ~(LIVE_NEW | LIVE_CONTENT))) return false;
        bytes += (uint64_t)p->width * p->height * 4 * LIVE_SLOTS;
        if (bytes > LIVE_BYTES) return false;
        for (unsigned j = 0; j < i; ++j)
            if (p->id == f->items[j].id) return false;
        int idx = find(s, p->id);
        if (p->flags & LIVE_NEW) {
            if (idx >= 0 || p->slot || !(p->flags & LIVE_CONTENT)) return false;
        } else {
            if (idx < 0) return false;
            const LiveItem *prev = &s->pool[idx].item;
            if (p->width != prev->width || p->height != prev->height ||
                p->slot != (prev->slot ^ !!(p->flags & LIVE_CONTENT))) return false;
        }
    }
    return true;
}

static bool import_child(ANativeWindow *win, int fd, Child *c, const LiveItem *p) {
    c->item = *p;
    const uint64_t usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
                           AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                           AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    for (int i = 0; i < LIVE_SLOTS; ++i) {
        AHardwareBuffer **b = &c->buffers[i];
        if (!reply(fd, LIVE_READY) ||
            AHardwareBuffer_recvHandleFromUnixSocket(fd, b) || !*b) return false;
        AHardwareBuffer_Desc desc;
        AHardwareBuffer_describe(*b, &desc);
        if (desc.width != p->width || desc.height != p->height || desc.layers != 1 ||
            desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
            (desc.usage & usage) != usage) return false;
    }
    char name[48];
    snprintf(name, sizeof(name), "xdesx window %u", p->id);
    c->layer = ASurfaceControl_createFromWindow(win, name);
    return c->layer != NULL;
}

static void detach(ASurfaceTransaction *t, Child *c) {
    ASurfaceTransaction_setVisibility(t, c->layer, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    ASurfaceTransaction_reparent(t, c->layer, NULL);
}

static void dispose(Child *c) {
    if (c->layer) ASurfaceControl_release(c->layer);
    for (int i = 0; i < LIVE_SLOTS; ++i)
        if (c->buffers[i]) AHardwareBuffer_release(c->buffers[i]);
    *c = (Child){0};
}

static void clear_scene(Scene *s) {
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    if (t) {
        unsigned changed = 0;
        for (int i = 0; i < CAPACITY; ++i) {
            Child *c = &s->pool[i];
            if (!c->layer) continue;
            detach(t, c);
            ++changed;
        }
        submit(t, changed);
    }
    for (int i = 0; i < CAPACITY; ++i) dispose(&s->pool[i]);
}

static int scale(int edge, int output, int desktop) {
    return (int)(((int64_t)edge * output + desktop / 2) / desktop);
}

/* Clip in X coordinates first. Mapping both edges independently avoids
 * seams where two adjacent windows round in opposite directions. */
static bool geometry(ASurfaceTransaction *t, ASurfaceControl *layer,
                     const Scene *s, const LiveFrame *f, const LiveItem *p) {
    int l = p->x < 0 ? 0 : p->x, r = p->x + (int)p->width;
    int top = p->y < 0 ? 0 : p->y, b = p->y + (int)p->height;
    if (r > (int)f->width) r = (int)f->width;
    if (b > (int)f->height) b = (int)f->height;
    ARect src = {l - p->x, top - p->y, r - p->x, b - p->y};
    ARect dst = {s->left + scale(l, s->width, f->width), s->top + scale(top, s->height, f->height),
                 s->left + scale(r, s->width, f->width), s->top + scale(b, s->height, f->height)};
    if (dst.left >= dst.right || dst.top >= dst.bottom) return false;
    ASurfaceTransaction_setGeometry(t, layer, &src, &dst, 0);
    return true;
}

static bool present(Scene *s, ANativeWindow *win, int fd, const LiveFrame *f) {
    unsigned order[CAPACITY] = {0};
    if (!valid_frame(s, f)) return false;
    for (unsigned i = 0; i < f->count; ++i) {
        const LiveItem *p = &f->items[i];
        int idx = find(s, p->flags & LIVE_NEW ? 0 : p->id);
        if (idx < 0) return false;
        if (p->flags & LIVE_NEW) {
            if (!import_child(win, fd, &s->pool[idx], p)) return false;
            ++s->imports;
        }
        order[idx] = i + 1;
    }
    if (s->surface_w != ANativeWindow_getWidth(win) || s->surface_h != ANativeWindow_getHeight(win))
        return false;
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    if (!t) return false;
    unsigned changed = 0;
    for (int i = 0; i < CAPACITY; ++i) {
        Child *c = &s->pool[i];
        if (!c->layer) continue;
        if (!order[i]) {
            detach(t, c);
            ++changed;
            continue;
        }
        const LiveItem *p = &f->items[order[i] - 1];
        bool moved = !c->z || c->item.x != p->x || c->item.y != p->y ||
                     s->desktop_w != f->width || s->desktop_h != f->height;
        if (!moved && c->z == order[i] && !(p->flags & LIVE_CONTENT)) continue;
        if (moved && !geometry(t, c->layer, s, f, p)) {
            ASurfaceTransaction_delete(t);
            return false;
        }
        if (!c->z) ASurfaceTransaction_setVisibility(t, c->layer, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
        if (c->z != order[i]) ASurfaceTransaction_setZOrder(t, c->layer, (int)order[i]);
        if (p->flags & LIVE_CONTENT) {
            /* The producer has already waited on the X copy fence. */
            ASurfaceTransaction_setBuffer(t, c->layer, c->buffers[p->slot], -1);
            ++s->copies;
        }
        c->item = *p;
        c->z = order[i];
        ++changed;
    }
    if (!submit(t, changed)) return false;
    for (int i = 0; i < CAPACITY; ++i)
        if (!order[i] && s->pool[i].layer) dispose(&s->pool[i]);
    s->desktop_w = f->width;
    s->desktop_h = f->height;
    ++s->frames;
    return reply(fd, LIVE_DONE);
}

static bool run_scene(ANativeWindow *win, int fd, int left, int top, int width, int height) {
    Scene s = {.surface_w = ANativeWindow_getWidth(win), .surface_h = ANativeWindow_getHeight(win),
               .left = left, .top = top, .width = width, .height = height};
    const struct timeval timeout = {.tv_sec = 2};
    if (left < 0 || top < 0 || width <= 0 || height <= 0 ||
        (int64_t)left + width > s.surface_w || (int64_t)top + height > s.surface_h ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        !reply(fd, LIVE_READY)) return false;

    bool ok = false;
    for (;;) {
        /* No heartbeat or idle timeout. Surface/session cancellation uses
         * shutdown(2); only partial frames and handle transfers have a limit. */
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int rc;
        do rc = poll(&p, 1, -1); while (rc < 0 && errno == EINTR);
        if (rc <= 0 || !(p.revents & (POLLIN | POLLHUP))) break;
        LiveFrame f;
        ssize_t n = recv(fd, &f, sizeof(f), MSG_WAITALL);
        if (!n) { ok = s.frames > 0; break; }
        if (n != (ssize_t)sizeof(f) || !present(&s, win, fd, &f)) break;
    }
    clear_scene(&s);
    __android_log_print(ANDROID_LOG_INFO, "XDesX", "Live scene %s: %u frames, %u imports, %u buffer updates",
                        ok ? "closed" : "aborted", s.frames, s.imports, s.copies);
    return ok;
}

#ifdef __ANDROID__
JNIEXPORT jboolean JNICALL Java_com_termux_x11_SurfaceProbe_live(
        JNIEnv *env, jclass type, jobject surface, jint fd, jint left, jint top, jint width, jint height) {
    (void)type;
    ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
    if (!win) return JNI_FALSE;
    bool ok = run_scene(win, fd, left, top, width, height);
    ANativeWindow_release(win);
    return ok ? JNI_TRUE : JNI_FALSE;
}
#endif
