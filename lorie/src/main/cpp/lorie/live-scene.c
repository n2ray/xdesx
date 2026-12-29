/* A complete stack per message. Slots belong to a pixmap generation, not
 * to a global frame number: an untouched window can stay on screen forever. */
#include "surface-receipt.h"
#include "../../../../../tools/xdesx/wm/live-wire.h"
#include <fcntl.h>
#include <inttypes.h>
#ifdef __ANDROID__
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <stdatomic.h>
#include <jni.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#include "live-gpu.h"
#define LIVE_GPU 1
#endif
#include <stdio.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "live-placement.h"
#include "live-motion.h"
#include "typing-rate.h"
#ifdef __ANDROID__
JNIEXPORT void JNICALL Java_com_termux_x11_SurfaceProbe_typingRate(JNIEnv *env,jclass type,jint hz) {
    (void)env; (void)type;
    request_typing(live_now_ns(),hz);
}
#endif

typedef struct {
    LiveItem item;
#ifdef LIVE_GPU
    LiveTexture textures[LIVE_SLOTS];
#endif
    ASurfaceControl *layer;
    AHardwareBuffer *buffers[LIVE_CAP_SLOTS];
    uint64_t bytes;
    unsigned z;
    uint32_t proxy;
    bool opaque; /* as last told to Android, whose default is translucent */
    ARect src, dst;
    int typing_hz;
} Child;

/* An entire stack can be replaced in one atomic transaction. Keep the old
 * generations until the new ones are installed, including on partial import. */
enum { CAPACITY = 2 * LIVE_MAX, PRESENCE_SLOTS = 4 };
typedef struct {
    uint32_t seq, lease;
    int fd;
} PendingPresent;

#ifdef LIVE_GPU
typedef struct {
    ASurfaceControl *layer;
    AHardwareBuffer *buffers[GPU_OUTPUT_SLOTS];
    int release[GPU_OUTPUT_SLOTS];
    unsigned next;
    uint64_t bytes;
} GpuRing;
#endif

typedef struct {
    Child pool[CAPACITY];
    bool unified;
    int slots;
    bool adaptive, hot, elastic, pair, phase60;
    uint64_t last_latch;
    uint64_t arrivals[4];
    unsigned cursor, probe;
    uint32_t deferred_seq;
    uint64_t deferred_apply;
    Receipt *deferred;
#ifdef LIVE_GPU
    LiveGpu gpu;
    GpuRing output;
#endif
    int surface_w, surface_h;
    int left, top, width, height;
    uint32_t desktop_w, desktop_h;
    uint32_t trace_seq, trace_id;
    PendingPresent pending[PRESENCE_SLOTS];
    unsigned layers, geometry, position, buffers, restack, retired;
    unsigned frames, copies, imports, peak_layers, peak_pending;
    uint64_t peak_bytes;
    size_t peak_fences;
    uint64_t typing_deadline;
    unsigned typing_frames;
} Scene;

/* A single deadline, serviced by the existing poll loop, never an idle
 * heartbeat. Zero cancels the seamless vote on every still-attached layer. */
#ifdef __ANDROID__
static void end_typing(Scene *s) {
    ASurfaceTransaction *t=ASurfaceTransaction_create();
    if (!t) {
        s->typing_deadline=live_now_ns()+100000000;
        return;
    }
    for (int i=0;i<CAPACITY;i++) {
        Child *c=&s->pool[i];
        if (!c->layer || !c->typing_hz) continue;
        ASurfaceTransaction_setFrameRate(t,c->layer,0,ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
        c->typing_hz=0;
    }
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    s->typing_deadline=0;
}
#endif

static void completed(void *cookie, ASurfaceTransactionStats *stats) {
    Receipt *r = cookie;
    if (r->trace) {
        r->timing.callback_ns = live_now_ns();
        r->timing.latch_ns = ASurfaceTransactionStats_getLatchTime(stats);
        r->timing.present_fd = ASurfaceTransactionStats_getPresentFenceFd(stats);
    }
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

/* Diagnostic only. Do not wait on a new fence for the sake of measuring it.
 * Zero means no timestamp was available at release, not a zero-latency frame. */
static uint64_t present_time(int fd) {
    uint64_t stamp = 0;
    if (fd < 0) return 0;
#ifdef __linux__
    struct sync_fence_info details[32] = {0};
    struct sync_file_info info = {.num_fences=32,.sync_fence_info=(uintptr_t)details};
    if (!ioctl(fd,SYNC_IOC_FILE_INFO,&info) && info.status == 1 && info.num_fences <= 32)
        for (unsigned i=0; i<info.num_fences; ++i)
            if (details[i].status == 1 && stamp < details[i].timestamp_ns) stamp = details[i].timestamp_ns;
#endif
    close(fd);
    return stamp;
}

/* The callback often precedes the present fence. Retain a bounded set only
 * in diagnostic runs. Never postpone LIVE_DONE or wait on a fence by itself. */
static uint64_t trace_present(Scene *s, int fd) {
    if (fd < 0) return 0;
    struct pollfd p = {.fd=fd, .events=POLLIN};
    if (poll(&p, 1, 0) != 0) return present_time(fd);
    for (unsigned i=0; i<PRESENCE_SLOTS; ++i) {
        if (s->pending[i].seq) continue;
        s->pending[i] = (PendingPresent){s->trace_seq, s->trace_id, fd};
        return 0;
    }
    close(fd);
    return 0;
}

/* Only this thread touches the outstanding receipt. The callback never owns
 * the Scene. On timeout await_release_counted hands disposal to the callback. */
static bool drain_pipeline(Scene *s) {
    Receipt *r=s->deferred;
    if (!r) return true;
    s->deferred=NULL;
    if (!s->deferred_seq) return await_release_counted(r,1200,&s->peak_fences,NULL,NULL);
    ReceiptTiming timing={.present_fd=-1};
    bool ok=await_release_counted(r,1200,&s->peak_fences,&timing,NULL);
    uint32_t saved=s->trace_seq;
    s->trace_seq=s->deferred_seq;
    uint64_t shown=trace_present(s,timing.present_fd);
    __android_log_print(ANDROID_LOG_INFO,"XDesX","live trace: seq=%u apply_ns=%"PRIu64
        " callback_ns=%"PRIu64" latch_ns=%"PRId64" present_ns=%"PRIu64" ok=%d piped=1",
        s->trace_seq,s->deferred_apply,timing.callback_ns,timing.latch_ns,shown,ok);
    s->trace_seq=saved;
    s->deferred_seq=0;
    return ok;
}

/* Submit N, finish N-1 before granting the producer permission to write N+1.
 * With three slots N+1 last held N-2. The release fence for that image is
 * on N-1 (or earlier for a less frequently updated window). Never advance
 * on failure, and drain before geometry, retirement or generation changes. */
static bool pipeline_content(Scene *s, ASurfaceTransaction *t, unsigned changed) {
    Receipt *next=new_receipt_for(changed);
    if (!next) { ASurfaceTransaction_delete(t); return false; }
    next->trace=s->trace_seq!=0;
    ASurfaceTransaction_setOnComplete(t,next,completed);
    uint64_t applied=next->trace ? live_now_ns() : 0;
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    bool ok=drain_pipeline(s);
    s->deferred=next;
    s->deferred_seq=s->trace_seq;
    s->deferred_apply=applied;
    return ok;
}

static bool wait_for_frame(Scene *s, int fd) {
    for (;;) {
        struct pollfd p[1 + PRESENCE_SLOTS] = {{.fd=fd, .events=POLLIN}};
        PendingPresent *map[PRESENCE_SLOTS];
        unsigned n = 0;
        for (unsigned i=0; i<PRESENCE_SLOTS; ++i) {
            if (!s->pending[i].seq) continue;
            map[n] = &s->pending[i];
            p[++n] = (struct pollfd){.fd=s->pending[i].fd, .events=POLLIN};
        }
        int rc;
        int delay=s->deferred ? 35 : -1;
#ifdef __ANDROID__
        if (s->typing_deadline) {
            delay=typing_timeout(s->typing_deadline,live_now_ns(),delay);
            if (!delay) { end_typing(s); continue; }
        }
#endif
        rc=poll(p,n+1,delay);
        if (rc<0 && errno==EINTR) continue;
        if (!rc && s->typing_deadline && !s->deferred) continue;
        if (!rc && s->deferred) {
            if (!drain_pipeline(s)) return false;
            continue;
        }
        if (rc <= 0) return false;
        for (unsigned i=0; i<n; ++i) {
            if (!p[i+1].revents) continue;
            PendingPresent *q = map[i];
            uint64_t shown = present_time(q->fd);
            if (shown) __android_log_print(ANDROID_LOG_INFO,"XDesX",
                "live presented: seq=%u lease=%u present_ns=%"PRIu64, q->seq, q->lease, shown);
            q->seq = 0;
        }
        if (p[0].revents) return (p[0].revents & (POLLIN | POLLHUP)) != 0;
    }
}

/* No completion callback runs on the render thread or references a Scene.
 * A missing callback or a stalled fence terminates this connection without
 * authorising further writes to the pair that was just displayed. */
static bool submit_transaction(Scene *s, ASurfaceTransaction *t, unsigned changed,
                               int *previous_release) {
    Receipt *r = NULL;
    uint64_t apply_ns = 0;
    bool paced=s->phase60 && changed==1 && s->buffers==1 && !s->geometry && !s->restack && !s->retired;
    if (changed) {
        r = new_receipt_for(changed);
        if (r) {
            r->trace = s->trace_seq != 0 || paced;
            ASurfaceTransaction_setOnComplete(t, r, completed);
        }
        if (s->trace_seq || paced) apply_ns = live_now_ns();
#ifdef __ANDROID__
        /* Keep a steady 60 Hz source in phase on 120 Hz displays. */
        if (paced && s->last_latch && apply_ns>s->last_latch) {
            uint64_t target=s->last_latch+22500000;
            if (target>apply_ns && target-apply_ns<22000000) {
                ASurfaceTransaction_setDesiredPresentTime(t,(int64_t)target);
            }
        }
#endif
        ASurfaceTransaction_apply(t);
    }
    ASurfaceTransaction_delete(t);
    ReceiptTiming timing = {.present_fd=-1};
    bool ok = !changed || (r && await_release_counted(r, 1200, &s->peak_fences,
                                                       (s->trace_seq || paced) ? &timing : NULL, previous_release));
    s->last_latch=paced && timing.latch_ns>0 ? (uint64_t)timing.latch_ns : 0;
    if (!s->trace_seq && timing.present_fd>=0) close(timing.present_fd);
    if (s->trace_seq && changed) {
        uint64_t released = live_now_ns();
        uint64_t shown = trace_present(s,timing.present_fd);
        __android_log_print(ANDROID_LOG_INFO,"XDesX","live trace: seq=%u apply_ns=%"PRIu64
                            " callback_ns=%"PRIu64" latch_ns=%"PRId64" present_ns=%"PRIu64
                            " release_ns=%"PRIu64" ok=%d lease=%u layers=%u changed=%u geometry=%u"
                            " position=%u buffers=%u restack=%u retired=%u",
                            s->trace_seq,apply_ns,timing.callback_ns,timing.latch_ns,shown,released,ok,
                            s->trace_id,s->layers,changed,s->geometry,s->position,s->buffers,s->restack,s->retired);
    }
    return ok;
}

static bool submit(Scene *s, ASurfaceTransaction *t, unsigned changed) {
    return submit_transaction(s, t, changed, NULL);
}

#include "direct-window.h"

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
    /* A hotplug can replace the desktop without changing its aspect ratio.
     * The lease belongs to the exact CVT mode used by the input transform. */
    if (f->width != s->desktop_w || f->height != s->desktop_h) return false;
    uint64_t bytes = 0;
    bool content = false;
    for (unsigned i = 0; i < f->count; ++i) {
        const LiveItem *p = &f->items[i];
        if (p->flags & LIVE_CONTENT) content = true;
        if (f->extra.xid[i] && !(f->extra.flags & LIVE_DIRECT)) return false;
        if (!p->id || !p->width || !p->height ||
            p->width > LIVE_LIMIT || p->height > LIVE_LIMIT ||
            p->x <= -(int)p->width || p->x >= (int)f->width ||
            p->y <= -(int)p->height || p->y >= (int)f->height ||
            (p->flags & ~(LIVE_NEW | LIVE_CONTENT | LIVE_OPAQUE))) return false;
        bytes += (uint64_t)p->width * p->height * 4 * ((f->extra.flags & LIVE_ELASTIC) ? 1 : ((f->extra.flags & LIVE_PIPE) ? 3 : 2));
        if (bytes > LIVE_BYTES) return false;
        for (unsigned j = 0; j < i; ++j)
            if (p->id == f->items[j].id) return false;
        int idx = find(s, p->id);
        if (p->flags & LIVE_NEW) {
            if (idx >= 0 || p->slot || !(p->flags & LIVE_CONTENT)) return false;
        } else {
            if (idx < 0) return false;
            /* Dropping an active direct lease must install a replacement
             * image. A position-only update cannot retire its last buffer. */
            if (s->pool[idx].proxy != f->extra.xid[i] && !(p->flags & LIVE_CONTENT)) return false;
            const LiveItem *prev = &s->pool[idx].item;
            if (p->width != prev->width || p->height != prev->height ||
                p->slot != ((p->flags & LIVE_CONTENT) ? live_next_slot(prev->slot,s->slots,s->pair) : prev->slot)) return false;
        }
    }
    return content || !(f->extra.flags & LIVE_ACQUIRE);
}

static bool import_buffers(int fd, Child *c, const LiveItem *p, int first, int end) {
    const uint64_t usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
                           AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                           AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    for (int i = first; i < end; ++i) {
        AHardwareBuffer **b = &c->buffers[i];
        if (!reply(fd, LIVE_READY) ||
            AHardwareBuffer_recvHandleFromUnixSocket(fd, b) || !*b) return false;
        AHardwareBuffer_Desc desc;
        AHardwareBuffer_describe(*b, &desc);
        if (desc.width != p->width || desc.height != p->height || desc.layers != 1 ||
            desc.stride < desc.width ||
            desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
            (desc.usage & usage) != usage) return false;
        uint64_t bytes = (uint64_t)desc.stride * desc.height * 4;
        if (bytes > LIVE_BYTES - c->bytes) return false;
        c->bytes += bytes;
    }
    return true;
}

static bool import_child(ANativeWindow *win, int fd, Child *c, const LiveItem *p, int slots) {
    c->item = *p;
    if (!import_buffers(fd,c,p,0,slots)) return false;
    if (!win) return true; /* GPU inputs need no individual SurfaceControls. */
    char name[48];
    snprintf(name, sizeof(name), "xdesx window %u", p->id);
    c->layer = ASurfaceControl_createFromWindow(win, name);
    return c->layer != NULL;
}

static void detach_layer(ASurfaceTransaction *t, ASurfaceControl *layer) {
    ASurfaceTransaction_setVisibility(t, layer, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    ASurfaceTransaction_reparent(t, layer, NULL);
}

static void detach(ASurfaceTransaction *t, Child *c) {
    if (c->proxy) { revoke_direct(c->layer); c->proxy=0; }
    detach_layer(t, c->layer);
}

static void dispose(Child *c) {
    if (c->proxy) revoke_direct(c->layer);
    if (c->layer) ASurfaceControl_release(c->layer);
    for (int i = 0; i < LIVE_CAP_SLOTS; ++i)
        if (c->buffers[i]) AHardwareBuffer_release(c->buffers[i]);
    *c = (Child){0};
}

static void clear_scene(Scene *s) {
    s->trace_seq = 0;
    for (unsigned i=0; i<PRESENCE_SLOTS; ++i) {
        if (s->pending[i].seq) close(s->pending[i].fd);
        s->pending[i].seq = 0;
    }
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    if (t) {
        unsigned changed = 0;
        for (int i = 0; i < CAPACITY; ++i) {
            Child *c = &s->pool[i];
            if (!c->layer) continue;
            detach(t, c);
            ++changed;
        }
#ifdef LIVE_GPU
        if (s->unified && s->output.layer) {
            detach_layer(t,s->output.layer);
            ++changed;
        }
#endif
        submit(s, t, changed);
    }
#ifdef LIVE_GPU
    if (s->unified) {
        for (int i=0; i<CAPACITY; ++i)
            for (int k=0; k<LIVE_SLOTS; ++k) gpu_forget(&s->gpu,&s->pool[i].textures[k]);
        gpu_destroy(&s->gpu);
        GpuRing *out = &s->output;
        if (out->layer) ASurfaceControl_release(out->layer);
        /* No later writes. SurfaceFlinger retains its own references. */
        for (unsigned i=0; i<GPU_OUTPUT_SLOTS; ++i) {
            if (out->release[i] >= 0) close(out->release[i]);
            if (out->buffers[i]) AHardwareBuffer_release(out->buffers[i]);
        }
    }
#endif
    for (int i = 0; i < CAPACITY; ++i) dispose(&s->pool[i]);
}

static bool geometry(ASurfaceTransaction *t, Child *c, Scene *s, const LiveFrame *f, const LiveItem *p) {
    ARect src, dst;
    if (!live_placement(p->x, p->y, p->width, p->height, f->width, f->height,
                        s->left, s->top, s->width, s->height, &src, &dst)) return false;
    if ((f->extra.flags & LIVE_MOTION) && c->z &&
        live_translation(c->src,c->dst,src,dst,p->width,p->height) && live_position(t,c->layer,dst)) {
        ++s->position;
    } else {
        ASurfaceTransaction_setGeometry(t, c->layer, &src, &dst, 0);
        ++s->geometry;
    }
    c->src = src;
    c->dst = dst;
    return true;
}

#ifdef LIVE_GPU
/* A GPU lease has a single opaque output. Neither the wallpaper nor any
 * individual client ever gets its own SurfaceControl on this path. */
static bool unified_init(Scene *s, ANativeWindow *win) {
    GpuRing *out=&s->output;
    for (unsigned i=0; i<GPU_OUTPUT_SLOTS; ++i) out->release[i]=-1;
    AHardwareBuffer_Desc desc={
        .width=s->desktop_w, .height=s->desktop_h, .layers=1,
        .format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
               AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY
    };
    if ((uint64_t)desc.width*desc.height*4*(LIVE_SLOTS+GPU_OUTPUT_SLOTS) > LIVE_BYTES ||
        !gpu_init(&s->gpu,desc.width,desc.height)) return false;
    for (int slot=0; slot<GPU_OUTPUT_SLOTS; ++slot) {
        if (AHardwareBuffer_allocate(&desc,&out->buffers[slot]) || !out->buffers[slot]) return false;
        AHardwareBuffer_Desc allocated;
        AHardwareBuffer_describe(out->buffers[slot],&allocated);
        out->bytes+=(uint64_t)allocated.stride*allocated.height*4;
        if (out->bytes+(uint64_t)desc.width*desc.height*4*LIVE_SLOTS > LIVE_BYTES) return false;
    }
    out->layer=ASurfaceControl_createFromWindow(win,"xdesx gpu desktop");
    return out->layer != NULL;
}

/* Each transaction releases the PREVIOUS output. Keep that fence with its
 * slot while we draw into the third buffer. Never advance on an invalid fence
 * or overwrite the buffer SurfaceFlinger is still reading. */
static bool output_writable(int *release) {
    if (*release < 0) return true;
    struct pollfd fence = {.fd=*release, .events=POLLIN};
    uint64_t deadline = live_now_ns() + UINT64_C(1200000000);
    int rc;
    do {
        uint64_t now = live_now_ns();
        if (now >= deadline) return false;
        rc = poll(&fence, 1, (int)((deadline-now+999999)/1000000));
    } while (rc < 0 && errno == EINTR);
    if (rc != 1 || fence.revents != POLLIN) return false;
    close(*release);
    *release=-1;
    return true;
}

static uint64_t thread_cpu_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);
    return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;
}

/* cpu_ns well below the sum of import and draw means we were preempted. The
 * same work costing more cpu_ns means a slower core or a lower clock. */
static void trace_gpu(const Scene *s, uint64_t cpu) {
    const uint64_t *m=s->gpu.mark;
    __android_log_print(ANDROID_LOG_INFO,"XDesX","live gpu: seq=%u lease=%u recv_ns=%"PRIu64
                        " slot_ns=%"PRIu64" acquire_ns=%"PRIu64" import_ns=%"PRIu64" draw_ns=%"PRIu64
                        " gpuwait_ns=%"PRIu64" cpu_ns=%"PRIu64" pixels=%"PRIu64,
                        s->trace_seq,s->trace_id,m[GPU_RECV],m[GPU_SLOT]-m[GPU_RECV],
                        m[GPU_ACQUIRE]-m[GPU_SLOT],m[GPU_IMPORT]-m[GPU_ACQUIRE],m[GPU_DRAW]-m[GPU_IMPORT],
                        m[GPU_WAIT]-m[GPU_DRAW],cpu,s->gpu.pixels);
}

static bool unified_present(Scene *s, const LiveFrame *f, int acquire, const unsigned *order) {
    GpuRing *out=&s->output;
    uint64_t cpu=s->gpu.trace ? thread_cpu_ns() : 0;
    AHardwareBuffer *inputs[LIVE_MAX]={0};
    LiveTexture *textures[LIVE_MAX]={0};
    for (int i=0; i<CAPACITY; ++i) {
        Child *c=&s->pool[i];
        if (!c->item.id) continue;
        if (!order[i]) {
            for (int k=0; k<LIVE_SLOTS; ++k) gpu_forget(&s->gpu,&c->textures[k]);
            dispose(c);
            ++s->retired;
            continue;
        }
        unsigned j=order[i]-1;
        c->item=f->items[j];
        inputs[j]=c->buffers[c->item.slot];
        textures[j]=&c->textures[c->item.slot];
        if (c->item.flags & LIVE_CONTENT) ++s->copies;
    }
    unsigned slot=out->next;
    unsigned previous=(slot+GPU_OUTPUT_SLOTS-1)%GPU_OUTPUT_SLOTS;
    if (!output_writable(&out->release[slot])) return false;
    gpu_mark(&s->gpu,GPU_SLOT);
    AHardwareBuffer *buffer=out->buffers[slot];
    /* gpu_draw still finishes sampling every X input before LIVE_DONE. */
    if (!gpu_draw(&s->gpu,f,inputs,textures,buffer,acquire)) return false;
    if (s->gpu.trace) trace_gpu(s,thread_cpu_ns()-cpu);
    ASurfaceTransaction *t=ASurfaceTransaction_create();
    if (!t) return false;
    if (!s->frames) {
        ARect src={0,0,(int)f->width,(int)f->height};
        ARect dst={s->left,s->top,s->left+s->width,s->top+s->height};
        ASurfaceTransaction_setGeometry(t,out->layer,&src,&dst,0);
        ASurfaceTransaction_setBufferTransparency(t,out->layer,ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
        ASurfaceTransaction_setZOrder(t,out->layer,1);
        ASurfaceTransaction_setVisibility(t,out->layer,ASURFACE_TRANSACTION_VISIBILITY_SHOW);
        s->geometry=s->restack=1;
    }
    ASurfaceTransaction_setBuffer(t,out->layer,buffer,-1);
    s->buffers=s->layers=s->peak_pending=1;
    /* Keep one transaction per callback. The first frame has no predecessor. */
    if (!submit_transaction(s,t,1,s->frames ? &out->release[previous] : NULL)) return false;
    out->next=(slot+1)%GPU_OUTPUT_SLOTS;
    if (!s->frames) __android_log_print(ANDROID_LOG_INFO,"XDesX",
        "Unified GPU active: %ux%u inputs=%u output-layers=1",f->width,f->height,f->count);
    return true;
}
#endif

/* Four intervals smooth the alternating 8/16 ms serial cadence. Hysteresis
 * avoids toggling at the crossover. Do not retain burst state across idle. */
static bool fast_arrivals(Scene *s, uint64_t now) {
    uint64_t last=s->arrivals[(s->cursor+3)%4];
    /* Serial backpressure may alias a fast source to exactly 60 Hz. Sample
     * the first four continuous gaps without that feedback, then classify.
     * An isolated update itself still drains synchronously. */
    if (!last || now-last>32000000) {
        s->probe=4;
        memset(s->arrivals,0,sizeof(s->arrivals));
        s->hot=false;
    }
    uint64_t old=s->arrivals[s->cursor];
    s->arrivals[s->cursor]=now;
    s->cursor=(s->cursor+1)%4;
    if (last && now-last<=32000000 && s->probe) {
        --s->probe;
        if (!old) return true;
    }
    if (old) {
        if (now-old<55000000) s->hot=true;
        if (now-old>60000000) s->hot=false;
    }
    return s->hot;
}

static bool present(Scene *s, ANativeWindow *win, int fd, const LiveFrame *f, int acquire) {
    unsigned order[CAPACITY] = {0};
    int slots=(f->extra.flags & LIVE_PIPE) ? 3 : 2;
    bool adaptive=!!(f->extra.flags & LIVE_ADAPT);
    if (adaptive && slots!=3) return false;
    if (s->slots && (slots!=s->slots || adaptive!=s->adaptive)) return false;
    bool elastic=!!(f->extra.flags & LIVE_ELASTIC);
    if (elastic && !adaptive) return false;
    if (s->slots && s->elastic!=elastic) return false;
    s->elastic=elastic;
    s->adaptive=adaptive;
    if (slots==3 && (s->unified || (f->extra.flags & (LIVE_TRACE|LIVE_DIRECT|LIVE_MOTION)))) return false;
    s->slots=slots;
    if (!valid_frame(s, f)) return false;
    uint64_t now=adaptive ? live_now_ns() : 0;
    bool hot=!adaptive || fast_arrivals(s,now);
#ifdef __ANDROID__
    int typing=elastic ? typing_frame(now) : 0;
    Child *recipient=NULL;
#endif
    /* A 2->3 transition must finish synchronously: the following triple
     * rotation may revisit the previous slot just replaced by this frame. */
    bool was_pair=s->pair;
    uint64_t oldest=s->arrivals[s->cursor];
    s->phase60=elastic && !hot && oldest && now-oldest>=45000000 && now-oldest<=56000000;
    bool content_only=slots==3 && hot && !was_pair && f->count==s->layers;
    unsigned dirty=0;
    for (unsigned i=0; content_only && i<f->count; ++i) {
        const LiveItem *p=&f->items[i];
        int idx=find(s,p->id);
        if (idx<0) {content_only=false;break;}
        const Child *c=&s->pool[idx];
        if ((p->flags & LIVE_NEW) || (elastic && !c->buffers[p->slot]) || c->z!=i+1 || c->item.x!=p->x ||
            c->item.y!=p->y || c->opaque!=!!(p->flags & LIVE_OPAQUE)) content_only=false;
        if (p->flags & LIVE_CONTENT) ++dirty;
    }
    content_only=content_only && (adaptive ? dirty>0 : dirty==1);
    if (!content_only && !drain_pipeline(s)) return false;
    if (s->unified && (!f->count || (f->extra.flags & (LIVE_DIRECT | LIVE_MOTION)) ||
        f->items[0].x || f->items[0].y || f->items[0].width != f->width ||
        f->items[0].height != f->height)) return false;
    s->layers = f->count;
    s->geometry = s->position = s->buffers = s->restack = s->retired = 0;
    uint64_t active = 0, resident = 0;
#ifdef LIVE_GPU
    if (s->unified) active=resident=s->output.bytes;
#endif
    for (int i = 0; i < CAPACITY; ++i) resident += s->pool[i].bytes;
    for (unsigned i = 0; i < f->count; ++i) {
        const LiveItem *p = &f->items[i];
        int idx = find(s, p->flags & LIVE_NEW ? 0 : p->id);
        if (idx < 0) return false;
        if (p->flags & LIVE_NEW) {
            if (!import_child(s->unified ? NULL : win, fd, &s->pool[idx], p, elastic ? 1 : s->slots)) return false;
            resident += s->pool[idx].bytes;
            ++s->imports;
        } else if (elastic && !s->pool[idx].buffers[p->slot]) {
            if (!(p->flags & LIVE_CONTENT)) return false;
            uint64_t before=s->pool[idx].bytes;
            if (!import_buffers(fd,&s->pool[idx],p,p->slot,p->slot+1)) return false;
            resident+=s->pool[idx].bytes-before;
        }
        active += s->pool[idx].bytes;
        if (active > LIVE_BYTES) return false;
        order[idx] = i + 1;
    }
    if (resident > s->peak_bytes) s->peak_bytes = resident;
    if (f->count > s->peak_layers) s->peak_layers = f->count;
    if (s->surface_w != ANativeWindow_getWidth(win) || s->surface_h != ANativeWindow_getHeight(win))
        return false;
#ifdef LIVE_GPU
    if (s->unified) {
        if (!unified_present(s,f,acquire,order)) return false;
        ++s->frames;
        return reply(fd,LIVE_DONE);
    }
#endif
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    if (!t) return false;
    unsigned changed = 0;
    for (int i = 0; i < CAPACITY; ++i) {
        Child *c = &s->pool[i];
        if (!c->layer) continue;
        if (!order[i]) {
            detach(t, c);
            ++s->retired;
            ++changed;
            continue;
        }
        const LiveItem *p = &f->items[order[i] - 1];
        uint32_t proxy = f->extra.xid[order[i]-1];
        if (c->proxy && (proxy != c->proxy || (p->flags & LIVE_CONTENT))) {
            revoke_direct(c->layer);
            c->proxy = 0;
        }
        bool moved = !c->z || c->item.x != p->x || c->item.y != p->y;
        bool opaque = p->flags & LIVE_OPAQUE;
        if (!moved && c->z == order[i] && !(p->flags & LIVE_CONTENT) && opaque == c->opaque) continue;
        if (moved && !geometry(t, c, s, f, p)) {
            ASurfaceTransaction_delete(t);
            return false;
        }
        if (!c->z) ASurfaceTransaction_setVisibility(t, c->layer, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
        if (opaque != c->opaque) {
            ASurfaceTransaction_setBufferTransparency(t, c->layer, opaque ?
                ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE : ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
            c->opaque = opaque;
        }
        if (c->z != order[i]) {
            ASurfaceTransaction_setZOrder(t, c->layer, (int)order[i]);
            ++s->restack;
        }
        if (p->flags & LIVE_CONTENT) {
            /* Android owns the descriptor passed to setBuffer. One copy
             * per updated layer, none for movement or restacking. */
            int copy = acquire < 0 ? -1 : fcntl(acquire,F_DUPFD_CLOEXEC,3);
            if (acquire >= 0 && copy < 0) {
                ASurfaceTransaction_delete(t);
                return false;
            }
            ASurfaceTransaction_setBuffer(t, c->layer, c->buffers[p->slot], copy);
#ifdef __ANDROID__
            recipient=c;
#endif

            ++s->copies;
            ++s->buffers;
        }
        c->item = *p;
        c->z = order[i];
        ++changed;
    }
#ifdef __ANDROID__
    /* Only a quiet, single-window key response can take this path. Keep
     * the two-buffer serial protocol and every acquire and release fence. */
    if (typing && !hot && !s->phase60 && recipient && changed==1 &&
        s->buffers==1 && !s->geometry && !s->restack && !s->retired) {
        if (recipient->typing_hz!=typing) {
            ASurfaceTransaction_setFrameRate(t,recipient->layer,(float)typing,
                                             ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
            recipient->typing_hz=typing;
        }
        ASurfaceTransaction_setDesiredPresentTime(t,(int64_t)live_now_ns());
        s->typing_deadline=now+220000000;
        ++s->typing_frames;
#ifdef XD_LAB_TIMING
        __android_log_print(ANDROID_LOG_INFO,"PipelineLab","typing_vote=%d count=%u",typing,s->typing_frames);
#endif
    }
#endif
    if (changed > s->peak_pending) s->peak_pending = changed;
    if (content_only && changed==dirty) {
        s->last_latch=0;
        if (!pipeline_content(s,t,changed)) return false;
    } else {
        if (!drain_pipeline(s)) { ASurfaceTransaction_delete(t); return false; }
        if (!submit(s,t,changed)) return false;
    }
    if (f->extra.flags & LIVE_DIRECT) {
        for (int i=0; i<CAPACITY; ++i) {
            Child *c=&s->pool[i];
            if (!order[i] || c->proxy) continue;
            c->proxy = f->extra.xid[order[i]-1];
            if (c->proxy) publish_direct(c->layer,c->proxy,c->item.width,c->item.height,fd);
        }
    }
    for (int i = 0; i < CAPACITY; ++i)
        if (!order[i] && s->pool[i].layer) dispose(&s->pool[i]);
    s->pair=elastic && !hot;
    if (s->pair) {
        for (int i=0;i<CAPACITY;i++) {
            Child *c=&s->pool[i];
            int drop=c->item.slot==2 ? 1 : 2;
            if (!order[i] || !c->buffers[drop]) continue;
            AHardwareBuffer_Desc d;
            AHardwareBuffer_describe(c->buffers[drop],&d);
            uint64_t b=(uint64_t)d.stride*d.height*4;
            c->bytes-=b; active-=b;
            AHardwareBuffer_release(c->buffers[drop]);
            c->buffers[drop]=NULL;
        }
    }
    ++s->frames;
    return reply(fd, s->pair ? LIVE_PAIR : (s->slots==3 ? LIVE_CREDIT : LIVE_DONE));
}

static bool run_scene(ANativeWindow *win, int fd, int left, int top, int width, int height,
                      int desktop_w, int desktop_h, bool unified) {
    Scene s = {.unified=unified, .surface_w = ANativeWindow_getWidth(win), .surface_h = ANativeWindow_getHeight(win),
               .left = left, .top = top, .width = width, .height = height,
               .desktop_w = desktop_w, .desktop_h = desktop_h};
    const struct timeval timeout = {.tv_sec = 2};
    if (left < 0 || top < 0 || width <= 0 || height <= 0 ||
        desktop_w <= 0 || desktop_h <= 0 || desktop_w > LIVE_LIMIT || desktop_h > LIVE_LIMIT ||
        (int64_t)left + width > s.surface_w || (int64_t)top + height > s.surface_h ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) return false;

    bool ok = false;
#ifdef LIVE_GPU
    if (unified && !unified_init(&s,win)) goto done;
#else
    if (unified) return false;
#endif
    if (!reply(fd, LIVE_READY)) goto done;
    for (;;) {
        /* No heartbeat or idle timeout. Surface/session cancellation uses
         * shutdown(2); only partial frames and handle transfers have a limit. */
        if (!wait_for_frame(&s, fd)) break;
        LiveFrame f;
        int acquire;
        int rc_frame = live_read_frame(fd,&f,&acquire);
        if (!rc_frame) { ok = s.frames > 0; break; }
        if (rc_frame < 0) break;
        s.trace_seq = (f.extra.flags & LIVE_TRACE) ? f.extra.seq : 0;
        s.trace_id = f.extra.trace_id;
#ifdef LIVE_GPU
        s.gpu.trace = s.trace_seq != 0;
        gpu_mark(&s.gpu,GPU_RECV);
#endif
        bool accepted = present(&s, win, fd, &f, acquire);
        s.trace_seq = 0;
        if (acquire >= 0) close(acquire);
        if (!accepted) break;
    }
done:
    if (unified && !ok) __android_log_print(ANDROID_LOG_WARN,"XDesX",
        "Unified GPU fallback after %u frames",s.frames);
    if (!drain_pipeline(&s)) ok=false;
    if (s.typing_frames)
        __android_log_print(ANDROID_LOG_INFO,"XDesX","typing frames=%u",s.typing_frames);
    atomic_store(&typing_content,0);
    atomic_store(&typing_request,0);
    clear_scene(&s);
    __android_log_print(ANDROID_LOG_INFO, "XDesX", "Live scene %s: %u frames, %u imports, %u buffer updates"
                        ", peak-layers=%u peak-resident-bytes=%llu peak-transaction-layers=%u peak-fences=%zu",
                        ok ? "closed" : "aborted", s.frames, s.imports, s.copies,
                        s.peak_layers, (unsigned long long)s.peak_bytes, s.peak_pending, s.peak_fences);
    return ok;
}

#ifdef __ANDROID__
JNIEXPORT jboolean JNICALL Java_com_termux_x11_SurfaceProbe_live(
        JNIEnv *env, jclass type, jobject surface, jint fd, jint left, jint top, jint width, jint height,
        jint desktop_w, jint desktop_h, jboolean unified) {
    (void)type;
    ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
    if (!win) return JNI_FALSE;
    bool ok = run_scene(win, fd, left, top, width, height, desktop_w, desktop_h, unified);
    ANativeWindow_release(win);
    return ok ? JNI_TRUE : JNI_FALSE;
}
#endif
