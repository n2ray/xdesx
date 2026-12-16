/* Compile the actual receiver with a deterministic SurfaceControl substitute.
 * Socket, worker, acknowledgement and release-fence waits are real. */
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include "../../../lorie/src/main/cpp/lorie/surface-receipt.h"

enum Failure { NONE, WRONG_SIZE, MISSING_OVERLAY, PARTIAL, LOST, RESIZE, BAD_SEQUENCE, BAD_STATS, STUCK };
static enum Failure fault;
static int imported, disposed, attached, detached, commits, live, pairfd[2];
typedef int ANativeWindow;
typedef int AHardwareBuffer;
typedef struct { int width, height, layers, format, usage; } AHardwareBuffer_Desc;
typedef struct { int left, top, right, bottom; } ARect;
typedef struct { int index; bool hidden; } ASurfaceControl;
static ASurfaceControl children[XD_LAYERS];
typedef struct { bool removal; int count; void *cookie; } ASurfaceTransaction;
typedef ASurfaceTransaction ASurfaceTransactionStats;
static void (*callback)(void *, ASurfaceTransactionStats *);
enum { AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE = 2,
       AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY = 4,
       ASURFACE_TRANSACTION_VISIBILITY_HIDE, ASURFACE_TRANSACTION_VISIBILITY_SHOW };
#define __android_log_print(...) ((void)0)
static int ANativeWindow_getWidth(ANativeWindow *w) {
    return fault == RESIZE && commits == 2 ? 800 : *w;
}
static int ANativeWindow_getHeight(ANativeWindow *w) { return *w / 2; }
static int AHardwareBuffer_recvHandleFromUnixSocket(int fd, AHardwareBuffer **b) {
    uint8_t id;
    if (recv(fd, &id, 1, 0) != 1) return -1;
    assert(id == imported++);
    *b = malloc(sizeof(**b));
    **b = id;
    return 0;
}
static void AHardwareBuffer_describe(AHardwareBuffer *b, AHardwareBuffer_Desc *d) {
    *d = (AHardwareBuffer_Desc){XD_WIDTH, XD_HEIGHT, 1, 1, 2 | 4};
    if (fault == MISSING_OVERLAY && *b == 3) d->usage &= ~AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    if (fault == WRONG_SIZE && *b == 3) ++d->height;
}
static void AHardwareBuffer_release(AHardwareBuffer *b) { ++disposed; free(b); }
static ASurfaceControl *ASurfaceControl_createFromWindow(ANativeWindow *w, const char *name) {
    assert(*w > 0 && *name);
    if (fault == PARTIAL && attached == 1) return NULL;
    int i = attached++;
    children[i] = (ASurfaceControl){i, false};
    ++live;
    return &children[i];
}
static void ASurfaceControl_release(ASurfaceControl *c) { assert(c->hidden); --live; }
static ASurfaceTransaction *ASurfaceTransaction_create(void) { return calloc(1,sizeof(ASurfaceTransaction)); }
static void ASurfaceTransaction_delete(ASurfaceTransaction *t) { free(t); }
static void ASurfaceTransaction_setVisibility(ASurfaceTransaction *t, ASurfaceControl *c, int v) {
    assert(c && (v == ASURFACE_TRANSACTION_VISIBILITY_SHOW || v == ASURFACE_TRANSACTION_VISIBILITY_HIDE));
    t->removal = v == ASURFACE_TRANSACTION_VISIBILITY_HIDE;
}
static void ASurfaceTransaction_reparent(ASurfaceTransaction *t, ASurfaceControl *c, void *parent) {
    assert(!parent && t->removal && c->index == t->count++);
}
static void ASurfaceTransaction_setGeometry(ASurfaceTransaction *t, ASurfaceControl *c,
                                            const ARect *from, const ARect *to, int transform) {
    assert(t && c && !transform && from->right == XD_WIDTH && from->bottom == XD_HEIGHT);
    assert(to->left >= 0 && to->right > to->left && to->right <= 1280);
    assert(to->top >= 0 && to->bottom > to->top && to->bottom <= 640);
}
static void ASurfaceTransaction_setZOrder(ASurfaceTransaction *t, ASurfaceControl *c, int z) {
    assert(t && z == c->index + 1);
}
static void ASurfaceTransaction_setBuffer(ASurfaceTransaction *t, ASurfaceControl *c, AHardwareBuffer *b, int f) {
    assert(f == -1 && *b == (commits % 2)*XD_LAYERS + c->index && c->index == t->count++);
}
static void ASurfaceTransaction_setOnComplete(ASurfaceTransaction *t, void *p,
                                             void (*fn)(void *, ASurfaceTransactionStats *)) {
    t->cookie = p;
    callback = fn;
}
static void ASurfaceTransaction_apply(ASurfaceTransaction *t) {
    if (t->removal) {
        detached = t->count;
        for (int i=0; i<detached; ++i) children[i].hidden = true;
    } else {
        assert(t->count == XD_LAYERS);
        ++commits;
    }
    callback(t->cookie,t);
}
static void ASurfaceTransactionStats_getASurfaceControls(ASurfaceTransactionStats *s,
                                                          ASurfaceControl ***out, size_t *n) {
    *n = fault == BAD_STATS && !s->removal ? 1 : s->count;
    *out = calloc(*n,sizeof(**out));
    for (size_t i = 0; i < *n; ++i) (*out)[i] = &children[i];
}
static void ASurfaceTransactionStats_releaseASurfaceControls(ASurfaceControl **list) { free(list); }
static int ASurfaceTransactionStats_getPreviousReleaseFenceFd(ASurfaceTransactionStats *s, ASurfaceControl *c) {
    if (!s->removal && commits == 2 && c->index == 1) return dup(pairfd[0]);
    return -1;
}
#include "../../../lorie/src/main/cpp/lorie/surface-probe.c"

static void *consumer(void *arg) {
    int w = 1280, fd = *(int *)arg;
    bool ok = run_probe(&w,fd);
    close(fd);
    assert(ok == (fault == NONE));
    return NULL;
}
static void expect(int fd, int value) {
    uint8_t b;
    ssize_t n = recv(fd, &b, 1, 0);
    if (value < 0) assert(n == 0);
    else assert(n == 1 && b == value);
}
static void check(enum Failure f) {
    fault=f;
    imported=disposed=attached=detached=commits=live=0;
    int sock[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,sock) && !pipe(pairfd));
    pthread_t thread;
    assert(!pthread_create(&thread,NULL,consumer,&sock[1]));
    int fd = sock[0];
    expect(fd,XD_READY);
    for (int i=0; i<XD_LAYERS*XD_SLOTS; ++i) {
        assert(reply(fd,i));
        if ((f == WRONG_SIZE || f == MISSING_OVERLAY) && i == 3) goto failed;
        expect(fd,XD_READY);
    }
    if (f == PARTIAL) goto failed;
    for (int frame=0; frame<XD_FRAMES; ++frame) {
        if (f == LOST && frame == 1) { shutdown(fd,SHUT_WR); goto failed; }
        assert(reply(fd,f == BAD_SEQUENCE ? 73 : frame));
        if (f == BAD_SEQUENCE || f == BAD_STATS || (f == RESIZE && frame == 2)) goto failed;
        if (frame == 1) {
            struct pollfd p = {.fd=fd,.events=POLLIN};
            assert(!poll(&p,1,25)); /* no ACK before previous release */
            if (f == STUCK) goto failed;
            assert(write(pairfd[1],"r",1)==1);
        }
        expect(fd,frame);
    }
failed:
    expect(fd,-1);
    assert(!pthread_join(thread,NULL));
    assert(!live && detached == attached && disposed == imported);
    if (f == NONE) assert(commits == XD_FRAMES);
    close(fd);
    close(pairfd[0]);
    close(pairfd[1]);
}

int main(void) {
    signal(SIGPIPE,SIG_IGN);
    alarm(15);
    for (int f=NONE; f<=STUCK; ++f) check(f);
    Receipt *late = new_receipt();
    int pipefd[2];
    assert(late && !pipe(pipefd));
    assert(!await_release(late,5));
    late->fences[0] = pipefd[0];
    handoff(late,true);
    assert(fcntl(pipefd[0],F_GETFD)==-1 && errno==EBADF);
    close(pipefd[1]);
    puts("PASS 60 frames, delayed release, bad buffer, missing overlay usage, partial setup, disconnect, resize, sequence, stats, stalled fence, late callback");
}
