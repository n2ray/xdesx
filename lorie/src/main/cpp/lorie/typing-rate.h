#pragma once
#include <stdatomic.h>
#include <stdint.h>

/* One live scene owns the output lease. The input thread only posts a
 * timestamp/rate pair, never a pointer into that scene or an input value. */
static _Atomic uint64_t typing_request;
static _Atomic uint64_t typing_content;

static inline void request_typing(uint64_t now, int hz) {
    uint64_t last=atomic_load(&typing_content);
    if (hz>=90 && hz<=120 && last && now>last && now-last>=80000000)
        atomic_store(&typing_request,(now & ~UINT64_C(255)) | (unsigned)hz);
}
static inline int typing_frame(uint64_t now) {
    atomic_store(&typing_content,now);
    uint64_t req=atomic_exchange(&typing_request,0);
    uint64_t t=req & ~UINT64_C(255);
    return t && now>=t && now-t<50000000 ? (int)(req & 255) : 0;
}
static inline int typing_timeout(uint64_t deadline, uint64_t now, int normal) {
    if (!deadline) return normal;
    if (now>=deadline) return 0;
    int delay=(int)((deadline-now+999999)/1000000);
    return normal<0 || delay<normal ? delay : normal;
}
