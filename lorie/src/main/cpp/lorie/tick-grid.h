#pragma once

#include <stdint.h>

// The X tick grid: which vsync callbacks take a tick, and for which vsync time. Host test: lorie/tests/tick-grid.c
//
// The interval in nanoseconds from a rate in Hz. 60 Hz is 16666666.67 ns, and the grid has to carry that
// fraction: an interval truncated to 16666 us walks a whole frame behind the phone in seven minutes of ticking.
static inline uint64_t lorieTickIntervalNs(uint32_t rate) {
    return 1000000000ull / (rate ? rate : 30);
}

// One vsync callback, at `now` - the callback's own vsync timestamp in ns (frameTimeNanos, CLOCK_MONOTONIC).
// `grid` is the vsync time the next tick is meant for and is carried between calls. Answers the vsync time this
// callback's tick stands for, or 0 when this callback is not its tick.
//
// The ticks sit on a grid of their own, one interval apart, and each is taken by the first callback at (or just
// before) its grid point, so the jitter of a busy looper lands on the tick and the grid stays put. Gating on
// "one interval since the last tick" instead moved the next tick by however late the callback was: a busy
// looper pushed the tick clock below the X rate for good (a 60 Hz desktop on a 120 Hz phone got ~51 ticks a
// second), and a panel whose rate is not a multiple of the X rate quantised the tick to its own vsyncs (60 Hz
// on a 75 Hz monitor came out at 37.5). The eighth of a frame is the slack a callback may arrive early by; the
// ticks the looper was too busy for are dropped rather than fired back to back, so a stall cannot burst
// presents into a few milliseconds.
static inline uint64_t lorieTickAt(uint64_t *grid, uint64_t interval, uint64_t now) {
    uint64_t g = *grid;

    // No grid yet, or this callback is a whole frame away from it (the chain had stopped, the rate changed, the
    // clock jumped): anchor on this vsync instead of catching ticks up from a grid that no longer means anything.
    if (!g || now + interval < g || now < g - interval)
        g = now;
    // The ticks the looper was too busy for are gone: the grid moves on to the last one that has passed.
    if (now >= g + interval)
        g += (now - g) / interval * interval;
    if (now + interval / 8 < g)
        return 0;
    *grid = g + interval;
    // The grid keeps the phase, the stamp never names a vsync in the future: a callback that arrived inside the
    // slack is stamped with the vsync it actually carries.
    return g <= now ? g : now;
}
