#pragma once

#include <stdint.h>

// The tick hand-off: the Choreographer's callback takes a tick, the server thread counts it. Host test:
// lorie/tests/tick-handoff.c
//
// What a redraw needs from the callback is one *pair*: how many ticks are queued, and the vsync time of the last
// of them. Published as two independent words - a count bumped, a stamp stored - the two can be read a tick
// apart. The redraw takes the count and then reads the stamp, a callback lands in between, and the redraw counts
// one MSC but stamps it with a vsync it does not stand for; that tick's vsync then comes back as the next MSC's
// stamp, so two MSCs share one UST and a client's timebase is off by a frame. The count and the stamp have to be
// read as one thing, which is what this is: a seqlock. The callback is the only writer, so a publish is
// "odd, write, even", and the server retries a publish it caught in progress (three stores - it never spins).
//
// Measured on the phone: 0 of 98 MSC repeats seen with the two-word hand-off, so the window is narrow - but it
// is a window, and a clock that is the base of every Present timebase has no business having one.

typedef struct {
    uint32_t seq;       // even: no publish in progress; odd: the callback is publishing
    uint32_t produced;  // how many ticks the callback has taken, ever
    uint64_t last;      // the vsync time (microseconds) of the last of them
    uint32_t counted;   // the server thread's own count: how many it has counted
} LorieTickHandoff;

// A tick taken by the callback, at the vsync it stands for (`ust`, microseconds).
static inline void lorieTickPublish(LorieTickHandoff *handoff, uint64_t ust) {
    uint32_t seq = __atomic_load_n(&handoff->seq, __ATOMIC_RELAXED);

    __atomic_store_n(&handoff->seq, seq + 1, __ATOMIC_RELEASE);   // odd: in progress
    handoff->produced++;
    handoff->last = ust;
    __atomic_store_n(&handoff->seq, seq + 2, __ATOMIC_RELEASE);   // even: the pair is there
}

// What a redraw stands for: the ticks taken since the last one, and the vsync time of the last of them. With no
// tick queued the clock still moves - one tick, on the moment the redraw ran (`now`).
static inline unsigned lorieTickTake(LorieTickHandoff *handoff, uint64_t now, uint64_t *ust) {
    uint32_t seq, produced;
    uint64_t last;

    for (;;) {
        seq = __atomic_load_n(&handoff->seq, __ATOMIC_ACQUIRE);
        if (seq & 1)
            continue;                                             // a publish is in progress: read it again
        produced = handoff->produced;
        last = handoff->last;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);                  // the reads above, before the check below
        if (__atomic_load_n(&handoff->seq, __ATOMIC_RELAXED) == seq)
            break;
    }

    unsigned ticks = produced - handoff->counted;

    if (!ticks) {
        *ust = now;
        return 1;
    }
    handoff->counted = produced;
    *ust = last;
    return ticks;
}
