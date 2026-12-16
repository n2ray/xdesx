#pragma once

#include <stdint.h>

// Keep the v1 shared bytes and their meanings. The producer publishes the coordinates
// before setting moved. The renderer takes that notification *before* sampling them:
// a later move must remain pending, even if it races a long GPU wait.
static inline void lorieMarkCursor(volatile uint8_t *moved) {
    __atomic_store_n(moved, 1, __ATOMIC_RELEASE);
}

static inline int lorieCursorPending(const volatile uint8_t *moved) {
    return __atomic_load_n(moved, __ATOMIC_ACQUIRE);
}

static inline int lorieClaimCursor(volatile uint8_t *moved) {
    return lorieCursorPending(moved) && __atomic_exchange_n(moved, 0, __ATOMIC_ACQ_REL);
}

static inline int lorieStorePosition(uint32_t *x, uint32_t *y, uint32_t nextX, uint32_t nextY) {
    if (__atomic_load_n(x, __ATOMIC_RELAXED) == nextX && __atomic_load_n(y, __ATOMIC_RELAXED) == nextY)
        return 0;
    __atomic_store_n(x, nextX, __ATOMIC_RELAXED);
    __atomic_store_n(y, nextY, __ATOMIC_RELAXED);
    return 1;
}

// Hiding needs one draw to erase the old cursor. Even an invisible pointer can
// pan the viewport while zoomed or when the keyboard covers some of the image.
static inline int lorieCursorCanSkip(int wasVisible, int visible, int zoom, int hiddenBottom) {
    return !wasVisible && !visible && zoom == 100 && !hiddenBottom;
}
