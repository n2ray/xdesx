#ifndef XDESX_SURFACE_RECEIPT_H
#define XDESX_SURFACE_RECEIPT_H
#include "../../../../../tools/xdesx/wm/surface-protocol.h"
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    uint64_t callback_ns;
    int64_t latch_ns;
    int present_fd;
} ReceiptTiming;

/* The callback may outlive both the worker and its Surface. Never store a JNI
 * reference, layer pointer or socket here. Only the worker may wait on fences. */
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    bool done, abandoned, valid;
    bool trace;
    ReceiptTiming timing;
    size_t count;
    int fences[];
} Receipt;

static Receipt *new_receipt_for(size_t count) {
    if (!count || count > (SIZE_MAX - sizeof(Receipt)) / sizeof(int)) return NULL;
    Receipt *r = calloc(1, sizeof(*r) + count * sizeof(int));
    if (!r) return NULL;
    if (pthread_mutex_init(&r->lock, NULL)) { free(r); return NULL; }
    if (pthread_cond_init(&r->ready, NULL)) {
        pthread_mutex_destroy(&r->lock);
        free(r);
        return NULL;
    }
    r->count = count;
    r->timing.present_fd = -1;
    for (size_t i = 0; i < count; ++i) r->fences[i] = -1;
    return r;
}

static inline Receipt *new_receipt(void) {
    return new_receipt_for(XD_LAYERS);
}

static void free_receipt(Receipt *r) {
    if (r->timing.present_fd >= 0) close(r->timing.present_fd);
    for (size_t i = 0; i < r->count; ++i)
        if (r->fences[i] >= 0) close(r->fences[i]);
    pthread_cond_destroy(&r->ready);
    pthread_mutex_destroy(&r->lock);
    free(r);
}

/* The callback owns its receipt until this handoff. */
static void handoff(Receipt *r, bool valid) {
    pthread_mutex_lock(&r->lock);
    bool abandoned = r->abandoned;
    r->valid = valid;
    r->done = true;
    pthread_cond_signal(&r->ready);
    pthread_mutex_unlock(&r->lock);
    if (abandoned) free_receipt(r);
}

/* Only a private single-layer output may take ownership of its old buffer's
 * release fence. A client-owned stack always waits before acknowledging it. */
static bool await_release_counted(Receipt *r, int timeout_ms, size_t *peak_fences,
                                  ReceiptTiming *timing, int *previous_release) {
    struct timespec deadline;
#ifdef __ANDROID__
    const clockid_t clock = CLOCK_MONOTONIC;
#else
    const clockid_t clock = CLOCK_REALTIME; /* host pthread_cond_timedwait */
#endif
    clock_gettime(clock, &deadline);
    deadline.tv_nsec += (long)timeout_ms * 1000000L;
    deadline.tv_sec += deadline.tv_nsec / 1000000000L;
    deadline.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&r->lock);
    while (!r->done) {
#ifdef __ANDROID__
        int rc = pthread_cond_clockwait(&r->ready, &r->lock, clock, &deadline);
#else
        int rc = pthread_cond_timedwait(&r->ready, &r->lock, &deadline);
#endif
        if (rc && !r->done) {
            r->abandoned = true;
            pthread_mutex_unlock(&r->lock);
            return false; /* a late callback owns disposal */
        }
    }
    pthread_mutex_unlock(&r->lock);

    bool ok = r->valid;
    if (peak_fences) {
        size_t fences = 0;
        for (size_t i = 0; i < r->count; ++i)
            if (r->fences[i] >= 0) ++fences;
        if (fences > *peak_fences) *peak_fences = fences;
    }
    if (ok && previous_release) {
        ok = r->count == 1 && *previous_release == -1;
        if (ok) {
            *previous_release = r->fences[0];
            r->fences[0] = -1;
        }
    }
    for (size_t i = 0; ok && i < r->count; ++i) {
        if (r->fences[i] == -1) continue;
        struct timespec now;
        clock_gettime(clock, &now);
        long left = (deadline.tv_sec - now.tv_sec) * 1000L +
                    (deadline.tv_nsec - now.tv_nsec) / 1000000L;
        struct pollfd fence = {.fd = r->fences[i], .events = POLLIN};
        ok = left > 0 && poll(&fence, 1, left > timeout_ms ? timeout_ms : (int)left) == 1 &&
             fence.revents == POLLIN;
    }
    if (timing) {
        *timing = r->timing;
        r->timing.present_fd = -1;
    }
    free_receipt(r);
    return ok;
}

static inline bool await_release(Receipt *r, int timeout_ms) {
    return await_release_counted(r, timeout_ms, NULL, NULL, NULL);
}
#endif
