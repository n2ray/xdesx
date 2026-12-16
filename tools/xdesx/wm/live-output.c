/*
 * The WM owns the X connection and submits at most one snapshot. Neither an
 * Android transaction, a stalled consumer nor a GPU fence can block its event
 * loop. The IPC worker only sees a frozen snapshot and the associated handles.
 */
#include "live-output.h"
#include "live-protocol.h"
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
} Target;

typedef struct {
    uint32_t id, width, height, slot;
    uint64_t version, bytes;
    Target targets[LIVE_SLOTS];
} Pool;

struct LiveOutput {
    Display *d;
    XRenderPictFormat *format;
    Pool pools[LIVE_MAX];
    uint64_t bytes, peak, copies, frames, moves;
    unsigned peak_layers;
    bool limited;
    /* Publishing LIVE_PENDING transfers read access to the IPC thread.
     * Publishing LIVE_PRESENTED returns ownership to the WM after release. */
    LiveFrame frame;
    AHardwareBuffer *handles[LIVE_MAX][LIVE_SLOTS];
    int fence;
    int socket, request, completion;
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
        for (int slot=0; slot<LIVE_SLOTS; ++slot) {
            AHardwareBuffer *b = out->pools[i].targets[slot].buffer;
            if (b) AHardwareBuffer_release(b);
        }
    if (out->fence >= 0) close(out->fence);
    if (out->socket >= 0) close(out->socket);
    if (out->request >= 0) close(out->request);
    if (out->completion >= 0) close(out->completion);
    free(out);
}

static bool expect(int fd, uint8_t expected) {
    uint8_t byte;
    return recv(fd,&byte,1,0) == 1 && byte == expected;
}

static bool transmit(LiveOutput *out) {
    if (out->fence >= 0) {
        struct pollfd waits[] = {
            {.fd=out->fence,.events=POLLIN}, {.fd=out->request,.events=POLLIN},
            {.fd=out->socket,.events=POLLIN}
        };
        int n = poll(waits,3,1500);
        close(out->fence);
        out->fence = -1;
        if (n != 1 || waits[0].revents != POLLIN) return false;
    }
    const LiveFrame *frame = &out->frame;
    int fd = out->socket;
    if (send(fd,frame,sizeof(*frame),MSG_NOSIGNAL) != sizeof(*frame)) return false;
    for (unsigned i=0; i<frame->count; ++i) {
        if (!(frame->items[i].flags & LIVE_NEW)) continue;
        for (int slot=0; slot<LIVE_SLOTS; ++slot)
            if (!expect(fd,LIVE_READY) ||
                AHardwareBuffer_sendHandleToUnixSocket(out->handles[i][slot],fd)) return false;
    }
    return expect(fd,LIVE_DONE);
}

static void *present(void *arg) {
    LiveOutput *out = arg;
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask,SIGPIPE);
    pthread_sigmask(SIG_BLOCK,&mask,NULL);
    struct pollfd waits[] = {
        {.fd=out->request,.events=POLLIN}, {.fd=out->socket,.events=POLLIN}
    };
    enum LiveState from = LIVE_CONNECTING;
    enum LiveState next = LIVE_READY_TO_SEND;
    if (!ahb_connect(out->socket,LIVE_REQUEST,LIVE_READY)) goto end;
    while (atomic_compare_exchange_strong(&out->state,&from,next)) {
        signal_fd(out->completion);
        /* No heartbeat: an idle scene sleeps until new content or peer EOF. */
        int n;
        do n = poll(waits,2,-1); while (n < 0 && errno == EINTR);
        if (n != 1 || waits[0].revents != POLLIN) break;
        drain_fd(out->request);
        if (atomic_load(&out->state) != LIVE_PENDING || !transmit(out)) break;
        from = LIVE_PENDING;
        next = LIVE_PRESENTED;
    }
end:
    shutdown(out->socket,SHUT_RDWR);
    atomic_store(&out->state,LIVE_FAILED);
    signal_fd(out->completion);
    unref(out);
    return NULL;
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
    for (int j=0; j<LIVE_SLOTS; ++j) {
        Target *t = &pool->targets[j];
        if (t->picture) XRenderFreePicture(d,t->picture);
        if (t->pixmap) XFreePixmap(d,t->pixmap);
    }
}

void live_close(LiveOutput *out) {
    if (!out) return;
    bool pending = atomic_exchange(&out->state,LIVE_FAILED) == LIVE_PENDING;
    shutdown(out->socket,SHUT_RDWR);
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
        for (int k=0; k<LIVE_SLOTS; ++k) AHardwareBuffer_release(p->targets[k].buffer);
        out->bytes -= p->bytes;
        *p = (Pool){0};
    }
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
    for (int i=0; i<LIVE_SLOTS; ++i) {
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

static void copy_picture(Display *d, Picture target, const LiveSource *src) {
    if (src->shape) {
        XRenderColor clear = {0};
        XRenderFillRectangle(d,PictOpClear,target,&clear,0,0,src->width,src->height);
        XFixesSetPictureClipRegion(d,target,src->border,src->border,src->shape);
    }
    XRenderComposite(d,PictOpSrc,src->picture,None,target,0,0,0,0,0,0,src->width,src->height);
    if (src->shape) XFixesSetPictureClipRegion(d,target,0,0,None);
}

bool live_send(LiveOutput *out, int width, int height, const LiveSource *sources, int count) {
    enum LiveState state = atomic_load(&out->state);
    if ((state != LIVE_PRESENTED && state != LIVE_READY_TO_SEND) ||
        width <= 0 || height <= 0 || width > LIVE_LIMIT || height > LIVE_LIMIT ||
        count < 0 || count > LIVE_MAX || (count && !sources)) return false;

    LiveFrame next = {.width=width,.height=height};
    const LiveSource *visible[LIVE_MAX];
    uint64_t required = 0;
    for (int i=0; i<count; ++i) {
        const LiveSource *s = &sources[i];
        if (!s->id || !s->picture || s->width <= 0 || s->height <= 0 ||
            s->width > LIVE_LIMIT || s->height > LIVE_LIMIT) return false;
        if (s->x >= width || s->y >= height || s->x <= -s->width || s->y <= -s->height) continue;
        for (unsigned j=0; j<next.count; ++j)
            if (s->id == next.items[j].id) return false;
        required += (uint64_t)s->width * s->height * 4 * LIVE_SLOTS;
        if (required > LIVE_BYTES) return false;
        visible[next.count] = s;
        next.items[next.count++] = (LiveItem){
            .id=s->id,.x=s->x,.y=s->y,.width=s->width,.height=s->height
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
        if (prev->id != item->id || prev->x != item->x || prev->y != item->y) changed = true;

        Pool *p = NULL, *empty = NULL;
        for (int j=0; j<LIVE_MAX; ++j) {
            if (out->pools[j].id == item->id) p = &out->pools[j];
            if (!out->pools[j].id) empty = &out->pools[j];
        }
        if (!p) {
            p = empty;
            if (!p || !allocate(out,p,item)) return false;
            item->flags = LIVE_NEW | LIVE_CONTENT;
            for (int k=0; k<LIVE_SLOTS; ++k) out->handles[i][k] = p->targets[k].buffer;
        } else if (p->width != item->width || p->height != item->height) {
            return false; /* resize must have a fresh generation */
        } else if (p->version != s->version) {
            p->slot ^= 1;
            item->flags = LIVE_CONTENT;
        }
        item->slot = p->slot;
        if (item->flags & LIVE_CONTENT) {
            Target *t = &p->targets[p->slot];
            copy_picture(out->d,t->picture,s);
            p->version = s->version;
            last_copy = t->pixmap;
            ++out->copies;
        }
    }
    if (!changed && !last_copy) return true;
    /* tod-glamor exports an EGL fence on the same ordered context used by
     * every XRender copy above. One fence covers the entire burst. */
    if (last_copy && (out->fence = ahb_copy_fence(out->d,last_copy)) < 0) return false;
    out->frame = next;
    if (!atomic_compare_exchange_strong(&out->state,&state,LIVE_PENDING)) return false;
    ++out->frames;
    if (next.count > out->peak_layers) out->peak_layers = next.count;
    if (!last_copy) ++out->moves;
    signal_fd(out->request);
    return true;
}
