/*
 * The WM owns the X connection and submits at most one snapshot. Neither an
 * Android transaction, a stalled consumer nor a GPU fence can block its event
 * loop. The IPC worker only sees a frozen snapshot and the associated handles.
 */
#include "live-output.h"
#include "live-wire.h"
#include <android/hardware_buffer.h>
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
    AHardwareBuffer *buffer;
    Picture picture;
    Pixmap pixmap;
    LiveVersions stored;
} Target;

typedef struct {
    uint32_t id, width, height, slot, proxy;
    uint64_t version, title_version, bytes;
    Target targets[LIVE_CAP_SLOTS];
} Pool;

struct LiveOutput {
    Display *d;
    XRenderPictFormat *format;
    Pool pools[LIVE_MAX];
    uint64_t bytes, peak, copies, frames, moves;
    unsigned peak_layers;
    bool limited;
    /* Publishing LIVE_PENDING transfers read access to the IPC thread.
     * Publishing LIVE_PRESENTED permits only the next cyclic slot. */
    LiveFrame frame;
    AHardwareBuffer *handles[LIVE_MAX][LIVE_CAP_SLOTS];
    int fence;
    int socket, extended_socket, request, completion;
    bool v3, async, trace, direct, motion;
    int slots;
    bool adaptive, elastic, pair;
    uint32_t trace_id;
    uint64_t start_ns, prep_ns, dri3_ns;
    _Atomic enum LiveState state;
    atomic_int refs;
};

static void signal_fd(int fd) {
    while (eventfd_write(fd,1) && errno == EINTR) {}
}

static void drain_fd(int fd) {
    eventfd_t value;
    while (eventfd_read(fd,&value) && errno == EINTR) {}
}

/* A close must not join an IPC thread. Retain the handles (but no X objects)
 * until both owners are done, even if cancellation interrupts a send. */
static void unref(LiveOutput *out) {
    if (atomic_fetch_sub(&out->refs,1) != 1) return;
    for (int i=0; i<LIVE_MAX; ++i)
        for (int slot=0; slot<LIVE_CAP_SLOTS; ++slot) {
            AHardwareBuffer *b = out->pools[i].targets[slot].buffer;
            if (b) AHardwareBuffer_release(b);
        }
    if (out->fence >= 0) close(out->fence);
    if (out->socket >= 0) close(out->socket);
    if (out->extended_socket >= 0) close(out->extended_socket);
    if (out->request >= 0) close(out->request);
    if (out->completion >= 0) close(out->completion);
    free(out);
}

static bool expect(int fd, uint8_t expected) {
    uint8_t byte;
    return recv(fd,&byte,1,0) == 1 && byte == expected;
}

static bool transmit(LiveOutput *out, int fd) {
    const LiveFrame *frame = &out->frame;
    bool trace = frame->extra.flags & LIVE_TRACE;
    uint64_t began = trace ? live_now_ns() : 0, sent = began;
    int fence = out->fence;
    out->fence = -1;
    bool ok = false;
    bool forward = false;
    if (fence >= 0 && out->v3 && out->async) {
        enum LiveFence kind = live_fence_type(fence);
        if (kind == LIVE_FENCE_ERROR) goto done;
        forward = kind == LIVE_SYNC_FILE;
    }
    if (fence >= 0 && !forward) {
        struct pollfd waits[] = {
            {.fd=fence,.events=POLLIN}, {.fd=out->request,.events=POLLIN},
            {.fd=fd,.events=POLLIN}
        };
        int n = poll(waits,3,1500);
        if (trace) sent = live_now_ns();
        if (n != 1 || waits[0].revents != POLLIN) goto done;
    }
    if (!live_write_frame(fd,frame,out->v3,forward ? fence : -1)) goto done;
    for (unsigned i=0; i<frame->count; ++i) {
        if (out->elastic) {
            AHardwareBuffer *b=out->handles[i][frame->items[i].slot];
            if (b && (!expect(fd,LIVE_READY) || AHardwareBuffer_sendHandleToUnixSocket(b,fd))) goto done;
            continue;
        }
        if (!(frame->items[i].flags & LIVE_NEW)) continue;
        for (int slot=0; slot<out->slots; ++slot)
            if (!expect(fd,LIVE_READY) ||
                AHardwareBuffer_sendHandleToUnixSocket(out->handles[i][slot],fd)) goto done;
    }
    if (out->elastic) {
        uint8_t ack;
        if (recv(fd,&ack,1,0)!=1 || (ack!=LIVE_CREDIT && ack!=LIVE_PAIR)) goto done;
        out->pair=ack==LIVE_PAIR;
        ok=true;
    } else ok = expect(fd,out->slots == 3 ? LIVE_CREDIT : LIVE_DONE);
done:
    if (fence >= 0) close(fence);
    if (trace) {
        unsigned copies = 0;
        for (unsigned i=0; i<frame->count; ++i) copies += !!(frame->items[i].flags & LIVE_CONTENT);
        fprintf(stderr,"xdesx-wm trace: seq=%u start_ns=%"PRIu64" copies=%u prep_ns=%"PRIu64
                " dri3_ns=%"PRIu64" wait_ns=%"PRIu64" ipc_ns=%"PRIu64" async=%d ok=%d v3=%d lease=%u sent_ns=%"PRIu64"\n",
                frame->extra.seq,out->start_ns,copies,out->prep_ns,out->dri3_ns,
                sent-began,live_now_ns()-sent,forward,ok,out->v3,out->trace_id,sent);
    }
    return ok;
}

static void *present(void *arg) {
    LiveOutput *out = arg;
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask,SIGPIPE);
    sigaddset(&mask,SIGALRM); /* the manager's own, see hang() in main.c */
    pthread_sigmask(SIG_BLOCK,&mask,NULL);
    /* Keep both socket numbers stable until unref: a concurrent close can
     * cancel either negotiation without shutting down an unrelated fd. */
    out->v3 = out->extended_socket >= 0 && ahb_connect(out->extended_socket,LIVE_REQUEST_V3,LIVE_READY);
    int fd = out->v3 ? out->extended_socket : out->socket;
    out->slots = out->v3 && out->async && !out->direct && !out->motion && !out->trace &&
                 getenv("XDESX_WM_PIPE") && !strcmp(getenv("XDESX_WM_PIPE"),"1") ? 3 : 2;
    out->elastic = out->elastic && out->adaptive && out->slots==3;
    if (!out->v3 && (atomic_load(&out->state) != LIVE_CONNECTING ||
                     !ahb_connect(fd,LIVE_REQUEST,LIVE_READY))) goto end;
    fprintf(stderr,"xdesx-wm live: protocol=%d async=%d trace=%d direct=%d motion=%d slots=%d elastic=%d\n",
            out->v3?3:2,out->v3 && out->async,out->trace,out->v3 && out->direct,out->v3 && out->motion,out->slots,out->elastic);
    struct pollfd waits[] = {
        {.fd=out->request,.events=POLLIN}, {.fd=fd,.events=POLLIN}
    };
    enum LiveState from = LIVE_CONNECTING;
    enum LiveState next = LIVE_READY_TO_SEND;
    while (atomic_compare_exchange_strong(&out->state,&from,next)) {
        signal_fd(out->completion);
        /* No heartbeat: an idle scene sleeps until new content or peer EOF. */
        int n;
        do n = poll(waits,2,-1); while (n < 0 && errno == EINTR);
        if (n != 1 || waits[0].revents != POLLIN) break;
        drain_fd(out->request);
        if (atomic_load(&out->state) != LIVE_PENDING || !transmit(out,fd)) break;
        from = LIVE_PENDING;
        next = LIVE_PRESENTED;
    }
end:
    shutdown(fd,SHUT_RDWR);
    atomic_store(&out->state,LIVE_FAILED);
    signal_fd(out->completion);
    unref(out);
    return NULL;
}

static bool enabled(const char *name) {
    const char *value = getenv(name);
    return value && !strcmp(value,"1");
}

LiveOutput *live_open(Display *d) {
    LiveOutput *out = calloc(1,sizeof(*out));
    if (!out) return NULL;
    out->d = d;
    out->format = XRenderFindStandardFormat(d,PictStandardARGB32);
    out->fence = -1;
    out->request = eventfd(0,EFD_CLOEXEC | EFD_NONBLOCK);
    out->completion = eventfd(0,EFD_CLOEXEC | EFD_NONBLOCK);
    out->socket = socket(AF_UNIX,SOCK_STREAM | SOCK_CLOEXEC,0);
    out->elastic = enabled("XDESX_WM_ELASTIC");
    out->adaptive = enabled("XDESX_WM_ADAPT");
    out->async = enabled("XDESX_WM_ASYNC");
    out->trace = enabled("XDESX_WM_TRACE");
    if (out->trace) {
        uint64_t stamp = live_now_ns();
        out->trace_id = (uint32_t)(stamp ^ (stamp >> 32) ^ (uint64_t)getpid()) | 1u;
    }
    out->direct = enabled("XDESX_WM_DIRECT");
    out->motion = enabled("XDESX_WM_MOTION");
    out->extended_socket = out->async || out->trace || out->direct || out->motion
                         ? socket(AF_UNIX,SOCK_STREAM | SOCK_CLOEXEC,0) : -1;
    atomic_init(&out->state,LIVE_CONNECTING);
    atomic_init(&out->refs,2);
    if (out->format && out->request >= 0 && out->completion >= 0 && out->socket >= 0) {
        pthread_t thread;
        if (!pthread_create(&thread,NULL,present,out)) {
            pthread_detach(thread);
            return out;
        }
    }
    atomic_store(&out->refs,1);
    unref(out);
    return NULL;
}

int live_fd(LiveOutput *out) { return out->completion; }

enum LiveState live_poll(LiveOutput *out) {
    drain_fd(out->completion);
    return atomic_load(&out->state);
}

bool live_limited(const LiveOutput *out) { return out->limited; }

/* Sample at teardown only. An unavailable procfs does not affect output. */
static int descriptor_count(void) {
    DIR *dir = opendir("/proc/self/fd");
    if (!dir) return -1;
    struct dirent *entry;
    int total = -1; /* exclude this directory */
    while ((entry = readdir(dir)) != NULL)
        if (entry->d_name[0] != '.') ++total;
    closedir(dir);
    return total;
}

static void drop_pictures(Display *d, Pool *pool) {
    for (int j=0; j<LIVE_CAP_SLOTS; ++j) {
        Target *t = &pool->targets[j];
        if (t->picture) XRenderFreePicture(d,t->picture);
        if (t->pixmap) XFreePixmap(d,t->pixmap);
    }
}

void live_close(LiveOutput *out) {
    if (!out) return;
    bool pending = atomic_exchange(&out->state,LIVE_FAILED) == LIVE_PENDING;
    shutdown(out->socket,SHUT_RDWR);
    if (out->extended_socket >= 0) shutdown(out->extended_socket,SHUT_RDWR);
    signal_fd(out->request);
    for (int i=0; i<LIVE_MAX; ++i) drop_pictures(out->d,&out->pools[i]);
    fprintf(stderr,"xdesx-wm live: submitted=%"PRIu64" copies=%"PRIu64
            " geometry-only=%"PRIu64" peak-bytes=%"PRIu64
            " peak-layers=%u in-flight=%d fds-at-close=%d\n",
            out->frames,out->copies,out->moves,out->peak,out->peak_layers,pending,descriptor_count());
    unref(out);
}

/* Retired surfaces can still be displayed by Android. They hold independent
 * references and will never be written again, even if the XID gets reused. */
static void retire_missing(LiveOutput *out, const LiveFrame *next) {
    for (int i=0; i<LIVE_MAX; ++i) {
        Pool *p = &out->pools[i];
        if (!p->id) continue;
        unsigned j = 0;
        while (j < next->count && next->items[j].id != p->id) ++j;
        if (j != next->count) continue;
        drop_pictures(out->d,p);
        for (int k=0; k<out->slots; ++k) if (p->targets[k].buffer) AHardwareBuffer_release(p->targets[k].buffer);
        out->bytes -= p->bytes;
        *p = (Pool){0};
    }
}

/* Called by the X owner only, after the IPC thread publishes a serial
 * receipt. A displayed third image remains pinned until it is replaced. */
static void trim_third(LiveOutput *out, Pool *p) {
    Target *t=&p->targets[p->slot==2 ? 1 : 2];
    if (!t->buffer) return;
    AHardwareBuffer_Desc d;
    AHardwareBuffer_describe(t->buffer,&d);
    uint64_t bytes=(uint64_t)d.stride*d.height*4;
    XRenderFreePicture(out->d,t->picture);
    XFreePixmap(out->d,t->pixmap);
    AHardwareBuffer_release(t->buffer);
    *t=(Target){0};
    out->bytes-=bytes;
    p->bytes-=bytes;
}

static bool allocate(LiveOutput *out, Pool *p, const LiveItem *item) {
    const AHardwareBuffer_Desc desc = {
        .width=item->width, .height=item->height, .layers=1,
        .format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
               AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY
    };
    p->id = item->id;
    p->width = desc.width;
    p->height = desc.height;
    int first=out->elastic ? (int)p->slot : 0;
    int end=out->elastic ? first+1 : out->slots;
    for (int i=first; i<end; ++i) {
        Target *t = &p->targets[i];
        if (AHardwareBuffer_allocate(&desc,&t->buffer)) {
            out->limited = true;
            return false;
        }
        AHardwareBuffer_Desc actual;
        AHardwareBuffer_describe(t->buffer,&actual);
        uint64_t bytes = (uint64_t)actual.stride * desc.height * 4;
        if (actual.stride < desc.width || bytes > LIVE_BYTES - out->bytes) {
            out->limited = true;
            return false;
        }
        out->bytes += bytes;
        p->bytes += bytes;
        if (out->bytes > out->peak) out->peak = out->bytes;
        t->pixmap = ahb_import(out->d,t->buffer);
        if (!t->pixmap) return false;
        t->picture = XRenderCreatePicture(out->d,t->pixmap,out->format,0,NULL);
        if (!t->picture) return false;
    }
    return true;
}

bool live_send(LiveOutput *out, int width, int height, const LiveSource *sources, int count) {
    enum LiveState state = atomic_load(&out->state);
    if ((state != LIVE_PRESENTED && state != LIVE_READY_TO_SEND) ||
        width <= 0 || height <= 0 || width > LIVE_LIMIT || height > LIVE_LIMIT ||
        count < 0 || count > LIVE_MAX || (count && !sources)) return false;

    LiveFrame next = {.width=width,.height=height};
    bool trace = out->trace && out->frames < LIVE_TRACE_LIMIT;
    if (trace) out->start_ns = live_now_ns();
    next.extra.seq = (uint32_t)(out->frames % UINT32_MAX) + 1;
    if (trace) {
        next.extra.flags |= LIVE_TRACE;
        next.extra.trace_id = out->trace_id;
    }
    if (out->v3 && out->direct) next.extra.flags |= LIVE_DIRECT;
    if (out->v3 && out->motion) next.extra.flags |= LIVE_MOTION;
    if (out->slots==3) next.extra.flags |= LIVE_PIPE | (out->adaptive ? LIVE_ADAPT : 0);
    if (out->elastic) {
        next.extra.flags |= LIVE_ELASTIC;
        memset(out->handles,0,sizeof(out->handles));
        if (out->pair)
            for (int k=0;k<LIVE_MAX;k++) trim_third(out,&out->pools[k]);
    }
    unsigned packed=0;
    const LiveSource *visible[LIVE_MAX];
    uint64_t required = 0;
    for (int i=0; i<count; ++i) {
        const LiveSource *s = &sources[i];
        if (!s->id || !s->picture || s->width <= 0 || s->height <= 0 ||
            s->width > LIVE_LIMIT || s->height > LIVE_LIMIT) return false;
        if (s->x >= width || s->y >= height || s->x <= -s->width || s->y <= -s->height) continue;
        for (unsigned j=0; j<next.count; ++j)
            if (s->id == next.items[j].id) return false;
        required += (uint64_t)s->width * s->height * 4 * (out->elastic ? 1 : out->slots);
        if (required > LIVE_BYTES) return false;
        if (s->title.height) ++packed;
        visible[next.count] = s;
        if (next.extra.flags & LIVE_DIRECT) next.extra.xid[next.count] = s->xid;
        next.items[next.count++] = (LiveItem){
            .id=s->id,.x=s->x,.y=s->y,.width=s->width,.height=s->height,
            .flags=s->opaque ? LIVE_OPAQUE : 0
        };
    }

    retire_missing(out,&next);
    Pixmap last_copy = None;
    bool changed = width != (int)out->frame.width || height != (int)out->frame.height ||
                   next.count != out->frame.count;
    for (unsigned i=0; i<next.count; ++i) {
        LiveItem *item = &next.items[i];
        const LiveSource *s = visible[i];
        const LiveItem *prev = &out->frame.items[i];
        if (prev->id != item->id || prev->x != item->x || prev->y != item->y ||
            (prev->flags ^ item->flags) & LIVE_OPAQUE) changed = true;

        Pool *p = NULL, *empty = NULL;
        for (int j=0; j<LIVE_MAX; ++j) {
            if (out->pools[j].id == item->id) p = &out->pools[j];
            if (!out->pools[j].id) empty = &out->pools[j];
        }
        if (!p) {
            p = empty;
            if (!p || !allocate(out,p,item)) return false;
            item->flags |= LIVE_NEW | LIVE_CONTENT;
            for (int k=0; k<out->slots; ++k) out->handles[i][k] = p->targets[k].buffer;
        } else if (p->width != item->width || p->height != item->height) {
            return false; /* resize must have a fresh generation */
        } else if (p->version != s->version || p->title_version != s->title.version || p->proxy != next.extra.xid[i]) {
            /* Even without damage, changing the owner of the content must
             * replace the previous direct buffer, never just reposition it. */
            p->slot = live_next_slot(p->slot,out->slots,out->pair);
            item->flags |= LIVE_CONTENT;
        }
        item->slot = p->slot;
        if (item->flags & LIVE_CONTENT) {
            Target *t = &p->targets[p->slot];
            bool added=out->elastic && !t->buffer;
            if (added) {
                if (!allocate(out,p,item)) return false;
                out->handles[i][p->slot]=t->buffer;
            }
            bool sample=trace && out->copies%16==0;
            bool fresh=added || (item->flags & LIVE_NEW) || p->proxy != next.extra.xid[i];
            LiveCopy copy=live_update_slot(out->d,t->picture,s,p->slot,fresh,sample,&t->stored);
            p->title_version=s->title.version;
            p->proxy=next.extra.xid[i];
            if (trace) fprintf(stderr,"xdesx-wm damage: seq=%u id=%u version=%"PRIu64
                " slot=%u clipped=%d sampled=%d pixels=%"PRId64" full=%d lease=%u\n",
                next.extra.seq,s->id,s->version,p->slot,copy.clipped,copy.clipped && sample,
                copy.pixels,s->width*s->height,out->trace_id);
            p->version = s->version;
            last_copy = t->pixmap;
            ++out->copies;
        }
    }
    if (!changed && !last_copy) return true;
    /* tod-glamor exports an EGL fence on the same ordered context used by
     * every XRender copy above. One fence covers the entire burst. */
    uint64_t before = trace ? live_now_ns() : 0;
    if (last_copy && (out->fence = ahb_copy_fence(out->d,last_copy)) < 0) return false;
    if (trace) {
        fprintf(stderr,"xdesx-wm stack: seq=%u lease=%u layers=%u packed=%u\n",
                next.extra.seq,out->trace_id,next.count,packed);
        out->prep_ns = before - out->start_ns;
        out->dri3_ns = last_copy ? live_now_ns() - before : 0;
    }
    out->frame = next;
    if (!atomic_compare_exchange_strong(&out->state,&state,LIVE_PENDING)) return false;
    ++out->frames;
    if (next.count > out->peak_layers) out->peak_layers = next.count;
    if (!last_copy) ++out->moves;
    signal_fd(out->request);
    return true;
}
