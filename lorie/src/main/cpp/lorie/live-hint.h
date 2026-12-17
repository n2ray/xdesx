#ifndef XDESX_LIVE_HINT_H
#define XDESX_LIVE_HINT_H

/* Optional scheduling hint for the thread that composes the desktop. Looked
 * up at run time: performance hints need Android 13, the app starts at 11. */
#include <stdbool.h>
#include <stdint.h>
#ifdef __ANDROID__
#include <dlfcn.h>
#include <unistd.h>
#endif

typedef struct {
    void *session;
    int (*report)(void *, int64_t);
    void (*close)(void *);
} LiveHint;

/* From receiving a frame to its completed GPU work. The fast group in beta.11
 * took about 4 ms, the slow one about 10 ms and missed the next latch. */
enum { LIVE_HINT_TARGET_NS = 5000000 };

static bool hint_open(LiveHint *h) {
#ifdef __ANDROID__
    void *(*manager)(void) = (void *(*)(void))dlsym(RTLD_DEFAULT,"APerformanceHint_getManager");
    void *(*create)(void *, const int32_t *, size_t, int64_t) =
        (void *(*)(void *, const int32_t *, size_t, int64_t))dlsym(RTLD_DEFAULT,"APerformanceHint_createSession");
    h->report = (int (*)(void *, int64_t))dlsym(RTLD_DEFAULT,"APerformanceHint_reportActualWorkDuration");
    h->close = (void (*)(void *))dlsym(RTLD_DEFAULT,"APerformanceHint_closeSession");
    if (!manager || !create || !h->report || !h->close) return false;
    void *m = manager();
    const int32_t self = gettid();
    h->session = m ? create(m,&self,1,LIVE_HINT_TARGET_NS) : NULL;
    return h->session != NULL;
#else
    (void)h;
    return false;
#endif
}

static void hint_report(LiveHint *h, uint64_t ns) {
    if (h->session && ns) h->report(h->session,(int64_t)ns);
}

static void hint_close(LiveHint *h) {
    if (h->session) h->close(h->session);
    *h = (LiveHint){0};
}
#endif
