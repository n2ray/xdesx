#ifndef XDESX_DIRECT_WINDOW_H
#define XDESX_DIRECT_WINDOW_H
/* A lease covers only a visible, unshaped rectangular proxy. The controller
 * and XdesxWindow live in the same process, in the same frame-sender DSO.
 * The lock protects the borrowed layer pointer until apply. Geometry and
 * the complete stacking order still belong to the WM. */
typedef struct {
    ASurfaceControl *layer;
    uint32_t cookie, width, height;
    int socket;
    bool direct, handoff;
} DirectLease;

static DirectLease leases[LIVE_MAX];
static pthread_mutex_t lease_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t lease_ready = PTHREAD_COND_INITIALIZER;

static void revoke_direct(ASurfaceControl *layer) {
    pthread_mutex_lock(&lease_lock);
    for (int i=0; i<LIVE_MAX; ++i) {
        while (leases[i].layer == layer && leases[i].handoff)
            pthread_cond_wait(&lease_ready,&lease_lock);
        if (leases[i].layer == layer) leases[i] = (DirectLease){0};
    }
    pthread_mutex_unlock(&lease_lock);
}

static void publish_direct(ASurfaceControl *layer, uint32_t cookie, uint32_t width,
                           uint32_t height, int fd) {
    if (!cookie) return;
    pthread_mutex_lock(&lease_lock);
    DirectLease *slot = NULL;
    for (int i=0; i<LIVE_MAX; ++i) {
        if (leases[i].layer == layer) { slot = &leases[i]; break; }
        if (!leases[i].layer) slot = &leases[i];
    }
    if (slot && !slot->handoff && (slot->layer != layer || slot->cookie != cookie))
        *slot = (DirectLease){layer, cookie, width, height, fd, false, false};
    pthread_mutex_unlock(&lease_lock);
}

/* Caller holds lease_lock. A stale XID, an ambiguous mapping or an old
 * virtual-display size must not route pixels to a different layer. */
static inline DirectLease *match_direct(uint32_t cookie, uint32_t width, uint32_t height) {
    DirectLease *found = NULL;
    if (!cookie) return NULL;
    for (int i=0; i<LIVE_MAX; ++i) {
        if (leases[i].cookie != cookie) continue;
        if (found || leases[i].handoff || leases[i].width != width || leases[i].height != height) return NULL;
        found = &leases[i];
    }
    return found;
}

/* Enter and leave with lease_lock held. Only this layer has a previous
 * WM buffer to retire. Other windows may submit or detach during the wait. */
static inline void retire_direct_slot(DirectLease *lease, Receipt *previous) {
    lease->handoff = true;
    pthread_mutex_unlock(&lease_lock);
    // A revoke on this layer must not acknowledge reuse before its fence.
    // Leave room for the scene's own 1200 ms wait within the WM's 1500 ms
    // IPC timeout. A late handoff takes down this session, never the fence.
    bool released = await_release(previous,250);
    pthread_mutex_lock(&lease_lock);
    if (!released) {
        shutdown(lease->socket,SHUT_RDWR);
        *lease = (DirectLease){0};
    } else {
        lease->handoff = false;
    }
    pthread_cond_broadcast(&lease_ready);
}

#ifdef __ANDROID__
#include <android/hardware_buffer_jni.h>
#include <dlfcn.h>

typedef void (*SetWithRelease)(ASurfaceTransaction *, ASurfaceControl *,
                              AHardwareBuffer *, int, void *, void (*)(void *, int));
static SetWithRelease set_with_release;
static pthread_once_t direct_once = PTHREAD_ONCE_INIT;
static void load_direct(void) {
    set_with_release = (SetWithRelease)dlsym(RTLD_DEFAULT,"ASurfaceTransaction_setBufferWithRelease");
}

typedef struct {
    JavaVM *vm;
    jobject image;
    jmethodID release;
} DirectImage;

/* Called even when a pending transaction is discarded. Do not wait on a
 * Binder thread. The Java callback owns the fence and schedules its wait. */
static void release_direct(void *ctx, int fd) {
    DirectImage *image = ctx;
    JavaVM *vm = image->vm;
    JNIEnv *env = NULL;
    bool attached = (*vm)->GetEnv(vm,(void **)&env,JNI_VERSION_1_6) != JNI_OK;
    if (!attached || (*vm)->AttachCurrentThread(vm,&env,NULL) == JNI_OK) {
        (*env)->CallVoidMethod(env,image->image,image->release,fd);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            __android_log_print(ANDROID_LOG_ERROR,"XDesX","Direct release dispatch failed");
        }
        (*env)->DeleteGlobalRef(env,image->image);
        if (attached) (*vm)->DetachCurrentThread(vm);
    } else {
        /* No Java VM during teardown. Never authorize reuse without release. */
        if (fd >= 0) close(fd);
    }
    free(image);
}

JNIEXPORT jboolean JNICALL Java_com_termux_x11_DirectWindow_offer(
        JNIEnv *env, jclass type, jint cookie, jobject buffer, jobject frame) {
    (void)type;
    pthread_once(&direct_once,load_direct);
    if (!set_with_release || !cookie || !buffer || !frame) return JNI_FALSE;
    AHardwareBuffer *native = AHardwareBuffer_fromHardwareBuffer(env,buffer);
    if (!native) return JNI_FALSE;
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(native,&desc);
    if (desc.layers != 1 || desc.stride < desc.width ||
        desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
        !(desc.usage & AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE) ||
        (desc.usage & AHARDWAREBUFFER_USAGE_PROTECTED_CONTENT)) return JNI_FALSE;
    pthread_mutex_lock(&lease_lock);
    DirectLease *lease = match_direct((uint32_t)cookie,desc.width,desc.height);
    if (!lease) { pthread_mutex_unlock(&lease_lock); return JNI_FALSE; }
    DirectImage *image = calloc(1,sizeof(*image));
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    Receipt *previous = lease->direct ? NULL : new_receipt_for(1);
    jclass klass = (*env)->GetObjectClass(env,frame);
    if (!image || !t || (!lease->direct && !previous) || !klass ||
        (*env)->GetJavaVM(env,&image->vm) != JNI_OK ||
        !(image->release=(*env)->GetMethodID(env,klass,"released","(I)V")) ||
        !(image->image=(*env)->NewGlobalRef(env,frame))) {
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        if (previous) free_receipt(previous);
        if (t) ASurfaceTransaction_delete(t);
        free(image);
        pthread_mutex_unlock(&lease_lock);
        return JNI_FALSE;
    }
    /* The first direct transaction also retires the WM's current slot.
     * Account for its release before the WM can recycle either buffer.
     * Future direct images use only their own per-buffer callback. */
    if (previous) ASurfaceTransaction_setOnComplete(t,previous,completed);
    set_with_release(t,lease->layer,native,-1,image,release_direct);
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    lease->direct = true;
    if (previous) retire_direct_slot(lease,previous);
    pthread_mutex_unlock(&lease_lock);
    return JNI_TRUE;
}
#endif
#endif
