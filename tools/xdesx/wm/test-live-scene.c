/* Exercise the real frame parser, transactions, release wait and disposal.
 * Only NDK objects are mocked. Run with cc -std=gnu11 -pthread. */
#include <assert.h>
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
typedef struct { unsigned z; bool hidden; AHardwareBuffer *shown; } ASurfaceControl;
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
#define __android_log_print(...) ((void)0)

static unsigned imports, released, created, removed, commits, copies, placements;
static int fence[2];
static bool delay, clean;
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
    if (!placements++) assert(to->left == 6 && from->left == 15);
    mark(t, c);
}
static void ASurfaceTransaction_setZOrder(ASurfaceTransaction *t, ASurfaceControl *c, int z) {
    assert(z > 0 && z <= LIVE_MAX);
    c->z = z;
    mark(t, c);
}
static void ASurfaceTransaction_setBuffer(ASurfaceTransaction *t, ASurfaceControl *c, AHardwareBuffer *b, int f) {
    assert(c->shown != b && b && f == -1 && c->z);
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
    return delay && commits == 3 && c->z == 1 ? dup(fence[0]) : -1;
}
#include "../../../lorie/src/main/cpp/lorie/live-scene.c"

static void *consumer(void *arg) {
    ANativeWindow win = {1292,646};
    int fd = *(int *)arg;
    clean = run_scene(&win, fd, 6, 3, 1280, 640, 640, 320);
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
    assert(send(fd, f, sizeof(*f), 0) == sizeof(*f));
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
    imports = released = created = removed = commits = copies = placements = 0;
    delay = test == NORMAL;
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(!pthread_create(&thread, NULL, consumer, &pair[1]));
    int fd = pair[0];
    expect(fd, LIVE_READY);
    LiveFrame f = {.width=640, .height=320, .count=2,
                   .items={{1,-15,4,320,200,LIVE_NEW|LIVE_CONTENT,0},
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
    f.count = 0;
    send_frame(fd, &f);
    expect(fd, LIVE_DONE);
finish:
    shutdown(fd, SHUT_WR);
    expect(fd, -1);
    assert(!pthread_join(thread, NULL));
    close(fd);
    assert(clean == (test == NORMAL) && released == imports && removed == created);
    if (test == NORMAL) assert(commits == 6 && copies == 4 && placements == 4 && imports == 6);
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
    signal(SIGPIPE, SIG_IGN);
    alarm(12);
    assert(!pipe(fence));
    for (int i = NORMAL; i <= PADDED; ++i) run(i);
    close(fence[0]);
    close(fence[1]);
    puts("PASS live layers: scale/clip, move/restack, release fence, replace, detach, stale mode, stride budget");
}
