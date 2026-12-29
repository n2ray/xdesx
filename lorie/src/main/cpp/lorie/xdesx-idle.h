#pragma once
#include <stdint.h>
#include <stdbool.h>

/* T admits a single intervening redraw. Require both the preceding export
 * and the previous key to be old enough to exclude a burst. All timestamps
 * are CLOCK_MONOTONIC on the X server thread. */
typedef struct {
    uint64_t latest, previous, key, trigger;
    bool armed;
} XdesxIdle;

static inline void xdesxExported(XdesxIdle *s, uint64_t now) {
    s->previous = s->latest;
    s->latest = now;
    s->armed = false;
}

static inline void xdesxKeyDown(XdesxIdle *s, uint64_t now, bool sparse) {
    bool isolated = sparse && s->previous && now - s->latest >= 180000000 &&
                    now - s->previous >= 800000000 && now - s->key >= 800000000;
    s->key = now;
    if (s->latest && now - s->trigger >= 500000000 &&
        (now - s->latest >= 500000000 || isolated)) {
        s->armed = true;
        s->trigger = now;
    }
}

static inline bool xdesxTakeIdle(XdesxIdle *s, uint64_t now) {
    bool armed = s->armed;
    s->armed = false;
    return armed && now - s->trigger < 50000000;
}
