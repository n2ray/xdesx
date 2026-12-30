// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

// One writer and one AAudio callback. Positions are stereo PCM16 frames.
// Bound the software FIFO independently from the device burst size.
#define MAC_RING 2048u
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "audio indices must be lock free");
typedef struct {
    uint32_t samples[MAC_RING];
    unsigned limit;
    atomic_uint head, tail, padding, shortages, calls;
    atomic_int failed;
    int empty; // callback only
} MacRing;

static inline void mac_ring_init(MacRing *r, unsigned limit) {
    r->limit=limit > MAC_RING ? MAC_RING : limit;
    atomic_init(&r->head,0); atomic_init(&r->tail,0);
    atomic_init(&r->padding,0); atomic_init(&r->shortages,0);
    atomic_init(&r->calls,0); atomic_init(&r->failed,0);
    r->empty=0;
}

static inline unsigned mac_push(MacRing *r,const void *src,unsigned n) {
    unsigned tail=atomic_load_explicit(&r->tail,memory_order_relaxed);
    unsigned used=tail-atomic_load_explicit(&r->head,memory_order_acquire);
    if (used>=r->limit) return 0;
    if (n>r->limit-used) n=r->limit-used;
    unsigned i=tail%MAC_RING, a=n<MAC_RING-i ? n : MAC_RING-i;
    memcpy(r->samples+i,src,a*4);
    if (n>a) memcpy(r->samples,(const uint8_t *)src+a*4,(n-a)*4);
    atomic_store_explicit(&r->tail,tail+n,memory_order_release);
    return n;
}

static inline void mac_pull(MacRing *r,void *dst,unsigned count) {
    unsigned head=atomic_load_explicit(&r->head,memory_order_relaxed);
    unsigned n=atomic_load_explicit(&r->tail,memory_order_acquire)-head;
    if (n>count) n=count;
    unsigned i=head%MAC_RING, a=n<MAC_RING-i ? n : MAC_RING-i;
    memcpy(dst,r->samples+i,a*4);
    if (n>a) memcpy((uint8_t *)dst+a*4,r->samples,(n-a)*4);
    if (n<count) {
        memset((uint8_t *)dst+n*4,0,(count-n)*4);
        atomic_fetch_add_explicit(&r->padding,count-n,memory_order_relaxed);
        if (!r->empty) atomic_fetch_add_explicit(&r->shortages,1,memory_order_relaxed);
    }
    r->empty=n<count;
    atomic_store_explicit(&r->head,head+n,memory_order_release);
    atomic_fetch_add_explicit(&r->calls,1,memory_order_relaxed);
}
