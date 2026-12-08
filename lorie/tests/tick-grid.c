// Host regression test: cc -std=c11 tick-grid.c -o tick-grid && ./tick-grid
//
// The tick grid decides how many X frames a second the desktop gets, on the panel it is on and under the frame
// rate limit. The case that matters: a callback timestamp is the vsync's own (it never arrives late - it may
// only not arrive at all), the panel's rate is not always a multiple of the X rate, and the looper does skip
// callbacks when the app is busy. Counting ticks over a synthetic run is the whole check.
#include "../src/main/cpp/lorie/tick-grid.h"
#include <assert.h>
#include <stdio.h>

typedef struct {
    int panel;        // Hz
    int rate;         // the X screen's rate (the frame rate limit when one holds)
    int skip;         // 0: every vsync delivered; n: every n-th callback never runs
    int stallEvery;   // 0: no stall; n: the looper is away once every n vsyncs...
    int stallMs;      // ...for this long
    double seconds;
    double expectTicksPerSecond;   // -1: no rate assertion, only the burst check
} run_t;

// Ticks taken over the run, and the worst number that fell into any 20 ms window.
static void run(const run_t r, double *perSecond, int *worstBurst) {
    uint64_t interval = lorieTickIntervalNs((uint32_t) r.rate);
    uint64_t period = 1000000000ull / (uint64_t) r.panel;
    uint64_t grid = 0, ticks = 0, t, last = 0;
    uint64_t window[1 << 16];
    unsigned n = 0, away = 0;
    uint64_t end = (uint64_t) (r.seconds * 1e9);

    for (t = period; t < end; t += period) {
        uint64_t now = t;
        if (r.skip && ++n % (unsigned) r.skip == 0)
            continue;                                  // that callback never ran
        if (r.stallEvery && ++away % (unsigned) r.stallEvery == 0) {
            t += (uint64_t) r.stallMs * 1000000ull;    // no callbacks at all while the looper is away
            now = t;
        }
        uint64_t vsync = lorieTickAt(&grid, interval, now);
        if (!vsync)
            continue;
        assert(vsync <= now);                          // a tick is never for a vsync in the future
        if (last) {
            assert(vsync > last);                      // and never twice for the same one
            if (!r.stallEvery)
                assert(vsync - last <= interval * 2);  // at most one missed vsync between ticks
        }
        last = vsync;
        if (ticks < sizeof(window) / sizeof(window[0]))
            window[ticks] = vsync;
        ticks++;
    }

    *perSecond = (double) ticks / r.seconds;
    *worstBurst = 0;
    for (uint64_t i = 0, j = 0; i < ticks && i < sizeof(window) / sizeof(window[0]); i++) {
        while (window[i] - window[j] > 20000000ull)
            j++;
        if ((int) (i - j + 1) > *worstBurst)
            *worstBurst = (int) (i - j + 1);
    }
}

static void check(const char *name, run_t r) {
    double perSecond;
    int burst;
    run(r, &perSecond, &burst);
    printf("%-42s %6.2f ticks/s", name, perSecond);
    if (r.expectTicksPerSecond >= 0) {
        printf("  (want %.1f)", r.expectTicksPerSecond);
        assert(perSecond > r.expectTicksPerSecond - 0.5 && perSecond < r.expectTicksPerSecond + 0.5);
    }
    // 20 ms holds one tick of a 60 Hz grid and two only across a boundary; anything more is presents fired
    // back to back after a stall.
    assert(burst <= 2);
    printf("  worst %d per 20 ms\n", burst);
}

int main(void) {
    // The phone: 120 Hz panel, the desktop at 60 and at 30.
    check("120 Hz panel, 60 Hz desktop", (run_t) { 120, 60, 0, 0, 0, 30, 60.0 });
    check("120 Hz panel, 30 Hz desktop", (run_t) { 120, 30, 0, 0, 0, 30, 30.0 });
    check("120 Hz panel, 60 Hz, 2 of 3 callbacks lost", (run_t) { 120, 60, 3, 0, 0, 30, 60.0 });
    check("120 Hz panel, 60 Hz, 200 ms stall every 2 s", (run_t) { 120, 60, 0, 240, 200, 30, -1 });
    // A slower phone, and the external displays: the X rate is a limit, not a divisor of the panel.
    check("60 Hz panel, 60 Hz desktop", (run_t) { 60, 60, 0, 0, 0, 30, 60.0 });
    check("75 Hz monitor, 60 Hz desktop", (run_t) { 75, 60, 0, 0, 0, 30, 60.0 });
    check("90 Hz monitor, 60 Hz desktop", (run_t) { 90, 60, 0, 0, 0, 30, 60.0 });
    check("90 Hz monitor, 30 Hz desktop", (run_t) { 90, 30, 0, 0, 0, 30, 30.0 });
    check("144 Hz monitor, 60 Hz desktop", (run_t) { 144, 60, 0, 0, 0, 30, 60.0 });
    // The interval is 16666666.67 ns, and the grid carries that fraction: half an hour at 60 Hz must not drift.
    check("60 Hz panel, 60 Hz desktop, 30 min", (run_t) { 60, 60, 0, 0, 0, 1800, 60.0 });
    printf("ok\n");
    return 0;
}
