/* Exercise the real frame parser, transactions, release wait and disposal.
 * Only NDK objects are mocked. Run with cc -std=gnu11 -pthread. */
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include "../../../lorie/src/main/cpp/lorie/surface-receipt.h"
#include "live-protocol.h"

typedef struct { int w, h; } ANativeWindow;
typedef struct { uint32_t width, height, layers, format; uint64_t usage; uint32_t stride; } AHardwareBuffer_Desc;
typedef struct { AHardwareBuffer_Desc desc; } AHardwareBuffer;
typedef struct { int left, top, right, bottom; } ARect;
typedef struct { unsigned z; bool hidden, opaque; AHardwareBuffer *shown; } ASurfaceControl;
typedef struct Transaction {
    ASurfaceControl *changed[2 * LIVE_MAX];
    size_t count;
    void *cookie;
    void (*cb)(void *, struct Transaction *);
} ASurfaceTransaction;
typedef ASurfaceTransaction ASurfaceTransactionStats;
enum { AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1, AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT = 2,
       AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE = 4, AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY = 8,
       ASURFACE_TRANSACTION_VISIBILITY_HIDE, ASURFACE_TRANSACTION_VISIBILITY_SHOW };
#define __android_log_print(level,tag,...) do { if (0) fprintf(stderr,__VA_ARGS__); } while (0)

static unsigned imports, released, created, removed, commits, copies, placements, opacities;
static int mock_acquire = -1, transferred[2], timing_fd = -1;
static unsigned transfers;
static int fence[2];
static bool delay, clean;
static int held[2], held_fd;
static bool unified;
static unsigned draws, allocated_outputs;
static AHardwareBuffer *targets[GPU_OUTPUT_SLOTS];
static int ANativeWindow_getWidth(ANativeWindow *w) { return w->w; }
static int ANativeWindow_getHeight(ANativeWindow *w) { return w->h; }
static int AHardwareBuffer_recvHandleFromUnixSocket(int fd, AHardwareBuffer **b) {
    AHardwareBuffer_Desc d;
    if (recv(fd, &d, sizeof(d), MSG_WAITALL) != sizeof(d)) return -1;
    *b = malloc(sizeof(**b));
    (*b)->desc = d;
    ++imports;
    return 0;
}
static void AHardwareBuffer_describe(AHardwareBuffer *b, AHardwareBuffer_Desc *out) { *out = b->desc; }
static void AHardwareBuffer_release(AHardwareBuffer *b) { ++released; free(b); }
static ASurfaceControl *ASurfaceControl_createFromWindow(ANativeWindow *win, const char *name) {
    assert(win && *name);
    ++created;
    return calloc(1, sizeof(ASurfaceControl));
}
static void ASurfaceControl_release(ASurfaceControl *c) { assert(c->hidden); ++removed; free(c); }
static ASurfaceTransaction *ASurfaceTransaction_create(void) { return calloc(1, sizeof(ASurfaceTransaction)); }
static void ASurfaceTransaction_delete(ASurfaceTransaction *t) { free(t); }
static void mark(ASurfaceTransaction *t, ASurfaceControl *c) {
    for (size_t i = 0; i < t->count; ++i) if (t->changed[i] == c) return;
    assert(t->count < 2 * LIVE_MAX);
    t->changed[t->count++] = c;
}
static void ASurfaceTransaction_setVisibility(ASurfaceTransaction *t, ASurfaceControl *c, int v) {
    c->hidden = v == ASURFACE_TRANSACTION_VISIBILITY_HIDE;
    mark(t, c);
}
static void ASurfaceTransaction_reparent(ASurfaceTransaction *t, ASurfaceControl *c, void *parent) {
    assert(t && !parent && c->hidden);
}
static void ASurfaceTransaction_setGeometry(ASurfaceTransaction *t, ASurfaceControl *c,
                                            const ARect *from, const ARect *to, int transform) {
    assert(!transform && to->left >= 6 && to->right <= 1286 && to->top >= 3 && to->bottom <= 643);
    assert(to->right - to->left == (from->right - from->left) * 2);
    assert(to->bottom - to->top == (from->bottom - from->top) * 2);
    if (!placements++) assert(to->left == 6 && from->left == (unified ? 0 : 15));
    mark(t, c);
}
static void ASurfaceTransaction_setZOrder(ASurfaceTransaction *t, ASurfaceControl *c, int z) {
    assert(z > 0 && z <= LIVE_MAX);
    c->z = z;
    mark(t, c);
}
static void ASurfaceTransaction_setBuffer(ASurfaceTransaction *t, ASurfaceControl *c, AHardwareBuffer *b, int f) {
    assert(c->shown != b && b && c->z);
    if (mock_acquire < 0) assert(f == -1);
    else {
        assert(f >= 0 && f != mock_acquire && transfers < 2);
        assert(fcntl(f,F_GETFD) == FD_CLOEXEC);
        transferred[transfers++] = f;
    }
    c->shown = b;
    ++copies;
    mark(t, c);
}
static void ASurfaceTransaction_setOnComplete(ASurfaceTransaction *t, void *p,
                                             void (*cb)(void *, ASurfaceTransactionStats *)) {
    t->cookie = p;
    t->cb = cb;
}
static void ASurfaceTransaction_apply(ASurfaceTransaction *t) {
    assert(t->count && t->cb);
    ++commits;
    t->cb(t->cookie, t);
}
static void ASurfaceTransactionStats_getASurfaceControls(ASurfaceTransactionStats *s,
                                                          ASurfaceControl ***out, size_t *n) {
    *n = s->count;
    *out = malloc(*n * sizeof(**out));
    memcpy(*out, s->changed, *n * sizeof(**out));
}
static void ASurfaceTransactionStats_releaseASurfaceControls(ASurfaceControl **list) { free(list); }
static int ASurfaceTransactionStats_getPreviousReleaseFenceFd(ASurfaceTransactionStats *s, ASurfaceControl *c) {
    assert(s && c);
    if (unified && commits == 2 && !c->hidden) {
        held_fd=dup(held[0]);
        assert(held_fd>=0);
        return held_fd;
    }
    return delay && commits == 3 && c->z == 1 ? dup(fence[0]) : -1;
}
static int64_t ASurfaceTransactionStats_getLatchTime(ASurfaceTransactionStats *s) {
    assert(s);
    return 1;
}
static int ASurfaceTransactionStats_getPresentFenceFd(ASurfaceTransactionStats *s) {
    assert(s);
    timing_fd = dup(fence[0]);
    assert(timing_fd >= 0);
    return timing_fd;
}
/* Keep the real scene loop and callback. test-live-gpu covers the shaders. */
#define LIVE_GPU 1
enum { ASURFACE_TRANSACTION_TRANSPARENCY_TRANSPARENT, ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT,
       ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE };
enum { GPU_RECV, GPU_SLOT, GPU_ACQUIRE, GPU_IMPORT, GPU_DRAW, GPU_WAIT, GPU_MARKS };
typedef struct { bool trace; uint64_t mark[GPU_MARKS], pixels; } LiveGpu;
typedef struct { int unused; } LiveTexture;
static void gpu_mark(LiveGpu *g, int stage) { if (g->trace) g->mark[stage] = 1; }
static int AHardwareBuffer_allocate(AHardwareBuffer_Desc *d, AHardwareBuffer **out) {
    assert(allocated_outputs < GPU_OUTPUT_SLOTS);
    *out=malloc(sizeof(**out));
    assert(*out);
    (*out)->desc=*d;
    (*out)->desc.stride=d->width;
    targets[allocated_outputs++]=*out;
    return 0;
}
static void ASurfaceTransaction_setBufferTransparency(ASurfaceTransaction *t, ASurfaceControl *c, int v) {
    bool opaque = v==ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE;
    assert(opaque != c->opaque && (opaque || (!unified && v==ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT)));
    c->opaque = opaque;
    ++opacities;
    mark(t,c);
}
static bool gpu_init(LiveGpu *g, int w, int h) { return g && w>0 && h>0; }
static void gpu_destroy(LiveGpu *g) { assert(g); }
static void gpu_forget(LiveGpu *g, LiveTexture *tex) { assert(g && tex); }
static bool gpu_draw(LiveGpu *g, const LiveFrame *f, AHardwareBuffer **inputs,
                     LiveTexture **textures, AHardwareBuffer *buffer, int acquire) {
    assert(g && f->count==1 && inputs[0] && textures[0] && acquire==-1);
    assert(buffer==targets[draws%GPU_OUTPUT_SLOTS]);
    if (draws==GPU_OUTPUT_SLOTS) {
        struct pollfd release={.fd=held[0],.events=POLLIN};
        assert(poll(&release,1,0)==1 && release.revents==POLLIN);
    }
    ++draws;
    return true;
}
#include "../../../lorie/src/main/cpp/lorie/live-scene.c"

static void *consumer(void *arg) {
    ANativeWindow win = {1292,646};
    int fd = *(int *)arg;
    clean = run_scene(&win, fd, 6, 3, 1280, 640, 640, 320, unified);
    close(fd);
    return NULL;
}
static void expect(int fd, int v) {
    uint8_t c;
    ssize_t n = recv(fd, &c, 1, 0);
    if (v == -1) assert(!n);
    else assert(n == 1 && c == v);
}
static void send_frame(int fd, const LiveFrame *f) {
    assert(live_write_frame(fd,f,false,-1));
}
enum Test { NORMAL, DUPLICATE, BAD_BUFFER, STALE_SLOT, BUDGET, PARTIAL, STALE_MODE, PADDED };
static void handles(int fd, const LiveItem *p, enum Test bad) {
    AHardwareBuffer_Desc d = {p->width, p->height, 1, 1, 2 | 4 | 8, p->width};
    for (int i = 0; i < LIVE_SLOTS; ++i) {
        expect(fd, LIVE_READY);
        if (bad == BAD_BUFFER && i == 1) d.usage &= ~AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
        if (bad == PADDED && i == 1) d.stride = LIVE_BYTES / p->height / 4;
        assert(send(fd, &d, sizeof(d), 0) == sizeof(d));
    }
}
static void run(enum Test test) {
    int pair[2];
    pthread_t thread;
    imports = released = created = removed = commits = copies = placements = opacities = 0;
    delay = test == NORMAL;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!pthread_create(&thread, NULL, consumer, &pair[1]));
    int fd = pair[0];
    expect(fd, LIVE_READY);
    LiveFrame f = {.width=640, .height=320, .count=2,
                   .items={{1,-15,4,320,200,LIVE_NEW|LIVE_CONTENT|LIVE_OPAQUE,0},
                           {2,450,50,240,280,LIVE_NEW|LIVE_CONTENT,0}}};
    if (test == DUPLICATE) f.items[1].id = 1;
    if (test == STALE_MODE) { f.width *= 2; f.height *= 2; }
    if (test == BUDGET) f.items[1].width = f.items[1].height = LIVE_LIMIT;
    if (test == PARTIAL) {
        assert(send(fd, &f, 20, 0) == 20);
        goto finish;
    }
    send_frame(fd, &f);
    if (test == DUPLICATE || test == BUDGET || test == STALE_MODE) goto finish;
    handles(fd, &f.items[0], NORMAL);
    handles(fd, &f.items[1], test);
    if (test == BAD_BUFFER || test == PADDED) goto finish;
    expect(fd, LIVE_DONE);
    f.items[0].flags = f.items[1].flags = 0;
    f.items[0].x += 40;
    send_frame(fd, &f);
    expect(fd, LIVE_DONE);
    send_frame(fd, &f); /* identical stack: no transaction */
    expect(fd, LIVE_DONE);
    f.items[0].flags = LIVE_CONTENT;
    if (test != STALE_SLOT) f.items[0].slot = 1;
    send_frame(fd, &f);
    if (test == STALE_SLOT) goto finish;
    struct pollfd p = {.fd=fd,.events=POLLIN};
    assert(!poll(&p, 1, 25)); /* replacement waits for the previous release */
    assert(write(fence[1], "r", 1) == 1);
    expect(fd, LIVE_DONE);
    f.items[0].flags = 0;
    LiveItem tmp = f.items[0];
    f.items[0] = f.items[1]; f.items[1] = tmp;
    send_frame(fd, &f); /* restack without replacing pixels */
    expect(fd, LIVE_DONE);
    f.items[0] = (LiveItem){3,40,40,320,210,LIVE_NEW|LIVE_CONTENT,0};
    f.count = 1;
    send_frame(fd, &f);
    handles(fd, &f.items[0], NORMAL);
    expect(fd, LIVE_DONE);
    f.items[0].flags = LIVE_OPAQUE; /* neither moved nor repainted */
    send_frame(fd, &f);
    expect(fd, LIVE_DONE);
    send_frame(fd, &f);
    expect(fd, LIVE_DONE);
    f.count = 0;
    send_frame(fd, &f);
    expect(fd, LIVE_DONE);
finish:
    shutdown(fd, SHUT_WR);
    expect(fd, -1);
    assert(!pthread_join(thread, NULL));
    close(fd);
    assert(clean == (test == NORMAL) && released == imports && removed == created);
    if (test == NORMAL) assert(commits == 7 && copies == 4 && placements == 4 && imports == 6 && opacities == 3);
}
static void check_v3(void) {
    int pair[2], received;
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    LiveFrame f = {.width=640,.height=320,.count=2,
                   .items={{1,-15,4,320,200,LIVE_CONTENT,1},
                           {2,450,50,240,280,LIVE_CONTENT,1}},
                   .extra={.seq=42,.flags=LIVE_TRACE|LIVE_DIRECT,.xid={733,0}}};
    LiveFrame wire;
    /* A v2 controller must see exactly the old prefix, even when the new
     * controller was requested but the v3 handshake failed. */
    assert(live_write_frame(pair[0],&f,false,-1));
    assert(live_write_frame(pair[0],&f,true,-1));
    assert(live_read_frame(pair[1],&wire,&received)==1 && received==-1);
    assert(!wire.extra.flags && !wire.extra.xid[0] && wire.count==2);
    assert(live_read_frame(pair[1],&wire,&received)==1 && received==-1);
    assert(wire.extra.seq==42 && wire.extra.xid[0]==733 && wire.count==2);
    int nullfd = open("/dev/null",O_RDONLY);
    assert(nullfd>=0 && live_fence_type(nullfd)==LIVE_LOCAL_WAIT);
    assert(!live_write_frame(pair[0],&f,false,nullfd));
    assert(live_write_frame(pair[0],&f,true,nullfd));
    assert(live_read_frame(pair[1],&wire,&received)==-1 && received==-1);
    close(nullfd);
    f.extra.flags |= 0x80;
    assert(live_write_frame(pair[0],&f,true,-1));
    assert(live_read_frame(pair[1],&wire,&received)==-1 && received==-1);
    f.extra.flags &= ~0x80u;
    /* Exercise descriptor transfer with a pipe in place of a GPU device.
     * The real parser above rejects non-sync_file descriptors. */
    assert(live_write_frame(pair[0],&f,true,fence[0]));
    assert(recv(pair[1],&wire,sizeof(wire),MSG_WAITALL)==sizeof(wire));
    assert(wire.count==(LIVE_EXTENDED|2) && (wire.extra.flags & LIVE_ACQUIRE));
    mock_acquire = live_read_right(pair[1]);
    assert(mock_acquire >= 0 && fcntl(mock_acquire,F_GETFD)==FD_CLOEXEC);
    f.extra.flags |= LIVE_ACQUIRE;
    ANativeWindow win = {1292,646};
    Scene scene = {.surface_w=1292,.surface_h=646,.left=6,.top=3,.width=1280,.height=640,
                   .desktop_w=640,.desktop_h=320,.trace_seq=f.extra.seq};
    delay = false;
    placements = 0;
    for (unsigned i=0; i<2; ++i) {
        Child *c=&scene.pool[i];
        c->item=f.items[i];
        c->item.slot=0;
        c->layer=ASurfaceControl_createFromWindow(&win,"mock");
        c->buffers[1]=calloc(1,sizeof(AHardwareBuffer));
        assert(c->buffers[1]);
    }
    assert(present(&scene,&win,pair[0],&f,mock_acquire));
    expect(pair[1],LIVE_DONE);
    assert(timing_fd>=0 && fcntl(timing_fd,F_GETFD)==-1 && errno==EBADF);
    assert(transfers==2 && transferred[0]!=transferred[1]);
    assert(match_direct(733,320,200) && !match_direct(733,200,320));
    assert(!close(transferred[0]) && !close(transferred[1]) && !close(mock_acquire));
    mock_acquire = -1;
    scene.trace_seq = 0;
    clear_scene(&scene);
    assert(!match_direct(733,320,200));
    uint8_t tag = LIVE_ACQUIRE;
    assert(send(pair[0],&tag,1,0)==1 && live_read_right(pair[1])==-1);
    close(pair[0]);
    close(pair[1]);
}

enum OutputTest { RELEASED, DISCONNECT, BROKEN_FENCE };
static void check_output(enum OutputTest test) {
    int pair[2];
    pthread_t thread;
    imports=released=created=removed=commits=copies=placements=draws=allocated_outputs=0;
    unified=true;
    delay=false;
    held_fd=-1;
    assert(!pipe(held) && !socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    assert(!pthread_create(&thread,NULL,consumer,&pair[1]));
    int fd=pair[0];
    expect(fd,LIVE_READY);
    LiveFrame f={.width=640,.height=320,.count=1,
                 .items={{1,0,0,640,320,LIVE_NEW|LIVE_CONTENT,0}}};
    send_frame(fd,&f);
    handles(fd,&f.items[0],NORMAL);
    expect(fd,LIVE_DONE);
    /* The second callback returns an unsignalled release fence for slot 0.
     * Slots 1 and 2 must finish even while the display retains slot 0. */
    f.items[0].flags=LIVE_CONTENT;
    for (unsigned i=1;i<GPU_OUTPUT_SLOTS;++i) {
        f.items[0].slot^=1;
        send_frame(fd,&f);
        expect(fd,LIVE_DONE);
    }
    if (test!=DISCONNECT) {
        f.items[0].slot^=1;
        send_frame(fd,&f);
        struct pollfd p={.fd=fd,.events=POLLIN};
        assert(!poll(&p,1,30));
        if (test==RELEASED) {
            assert(write(held[1],"r",1)==1);
            expect(fd,LIVE_DONE);
        } else {
            close(held[1]);
            expect(fd,-1);
        }
    }
    close(fd);
    assert(!pthread_join(thread,NULL));
    assert(clean==(test!=BROKEN_FENCE));
    assert(draws==GPU_OUTPUT_SLOTS+(test==RELEASED));
    assert(allocated_outputs==GPU_OUTPUT_SLOTS && released==GPU_OUTPUT_SLOTS+LIVE_SLOTS);
    assert(created==1 && removed==1);
    assert(held_fd>=0 && fcntl(held_fd,F_GETFD)==-1 && errno==EBADF);
    close(held[0]);
    if (test!=BROKEN_FENCE) close(held[1]);
    unified=false;
}

int main(void) {
    ARect src, dst, right;
    assert(live_placement(-3,-8,24,24,1504,720,6,3,3008,1440,&src,&dst));
    assert(src.left==3 && src.top==8 && dst.left==6 && dst.top==3);
    assert(live_placement(1499,714,24,24,1504,720,6,3,3008,1440,&src,&dst));
    assert(src.right==5 && src.bottom==6 && dst.right==3014 && dst.bottom==1443);
    assert(!live_placement(1504,50,24,24,1504,720,6,3,3008,1440,&src,&dst));
    /* A resize outline can cross the edge of a downscaled desktop. */
    assert(live_placement(3839,2159,3,3,3840,2160,6,3,1920,1080,&src,&dst));
    assert(src.right==1 && src.bottom==1);
    assert(dst.left==1925 && dst.right==1926 && dst.top==1082 && dst.bottom==1083);
    assert(live_placement(-2,-2,3,3,3840,2160,6,3,960,540,&src,&dst));
    assert(src.left==2 && src.top==2);
    assert(dst.left==6 && dst.right==7 && dst.top==3 && dst.bottom==4);
    assert(!live_placement(3840,100,3,2160,3840,2160,0,0,1920,1080,&src,&dst));
    assert(!live_placement(10,12,3,3,3840,2160,0,0,0,1080,&src,&dst));
    assert(live_placement(0,0,197,300,1504,720,2,7,2133,1021,&src,&dst));
    assert(live_placement(197,0,300,300,1504,720,2,7,2133,1021,&src,&right));
    assert(dst.right==right.left);
    ARect full = {0,0,100,100}, shifted = {6,7,106,107}, clip = {3,0,100,100};
    assert(live_translation(full,full,full,shifted,100,100));
    assert(!live_translation(clip,full,full,shifted,100,100));
    assert(!live_translation(clip,full,clip,shifted,100,100));
    /* Phone viewport: a 24 px cursor at 2x, then clipped at the right edge. */
    ARect src2, dst2;
    assert(live_placement(301,387,24,24,720,800,0,169,1440,1600,&src,&dst));
    assert(live_placement(696,388,24,24,720,800,0,169,1440,1600,&src2,&dst2));
    assert(dst2.left==1392 && dst2.top==945 && live_translation(src,dst,src2,dst2,24,24));
    assert(live_placement(697,388,24,24,720,800,0,169,1440,1600,&src,&dst));
    assert(!live_translation(src2,dst2,src,dst,24,24));
    assert(!live_translation(src,dst,src2,dst2,24,24));
    shifted.right++;
    assert(!live_translation(full,full,full,shifted,100,100));
    signal(SIGPIPE, SIG_IGN);
    alarm(12);
    assert(!pipe(fence));
    for (int i = NORMAL; i <= PADDED; ++i) run(i);
    check_v3();
    check_output(RELEASED);
    check_output(DISCONNECT);
    check_output(BROKEN_FENCE);
    puts("PASS GPU output slots: overlap, delayed reuse, disconnect, broken fence and cleanup");
    int pipefd[2], fds[PRESENCE_SLOTS+1];
    assert(!pipe(pipefd));
    Scene pending = {.trace_seq=31, .trace_id=7};
    for (unsigned i=0; i<=PRESENCE_SLOTS; ++i) {
        fds[i] = dup(pipefd[0]);
        assert(fds[i]>=0 && !trace_present(&pending,fds[i]));
        pending.trace_seq++;
    }
    assert(fcntl(fds[PRESENCE_SLOTS],F_GETFD)==-1 && errno==EBADF);
    assert(pending.pending[0].seq==31 && pending.pending[0].lease==7);
    assert(write(pipefd[1],"r",1)==1 && wait_for_frame(&pending,pipefd[0]));
    for (unsigned i=0; i<PRESENCE_SLOTS; ++i) {
        assert(!pending.pending[i].seq);
        assert(fcntl(fds[i],F_GETFD)==-1 && errno==EBADF);
    }
    char byte;
    assert(read(pipefd[0],&byte,1)==1);
    assert(!trace_present(&pending,pipefd[0]));
    clear_scene(&pending);
    assert(fcntl(pipefd[0],F_GETFD)==-1 && errno==EBADF);
    close(pipefd[1]);
    close(fence[0]);
    close(fence[1]);
    puts("PASS live layers: scale/clip, move/restack, release fence, replace, detach, stale mode, stride budget, v2/v3, acquire ownership, invalid rights, trace, direct token");
    return 0;
}
