package com.termux.x11;

import static com.termux.x11.MemoryPressure.Tier.*;

/** Repeated trim notifications, multi-display visibility and launch-triggered pressure. */
public final class MemoryPressureCheck {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    public static void main(String[] args) {
        check(MemoryPressure.trim(0, false) == NONE);
        check(MemoryPressure.trim(5, true) == CACHES);
        check(MemoryPressure.trim(10, true) == IDLE_WINDOWS);
        check(MemoryPressure.trim(15, true) == ALL_FREE);
        check(MemoryPressure.trim(20, true) == NONE);
        check(MemoryPressure.trim(20, false) == IDLE_WINDOWS);
        check(MemoryPressure.trim(40, true) == ALL_FREE);
        check(MemoryPressure.trim(80, false) == ALL_FREE);
        check(MemoryPressure.sample(false, 0, 0) == NONE);
        check(MemoryPressure.sample(true, 2000, 0) == ALL_FREE);
        check(MemoryPressure.sample(false, 1000, 1000) == ALL_FREE);
        check(MemoryPressure.sample(false, 1250, 1000) == IDLE_WINDOWS);
        check(MemoryPressure.sample(false, 1500, 1000) == CACHES);
        check(MemoryPressure.sample(false, 1501, 1000) == NONE);
        check(!MemoryPressure.trimWindow(CACHES, true));
        check(!MemoryPressure.trimWindow(IDLE_WINDOWS, false));
        check(MemoryPressure.trimWindow(IDLE_WINDOWS, true));
        check(MemoryPressure.trimWindow(ALL_FREE, false));
        MemoryPressure m = new MemoryPressure();
        check(m.afterLaunch(0));
        check(!m.afterLaunch(4999));
        check(m.afterLaunch(5000));
        check(!m.accept(NONE, 0));
        check(m.accept(CACHES, 1));
        check(!m.accept(CACHES, 2));
        check(m.accept(ALL_FREE, 3));
        check(!m.accept(IDLE_WINDOWS, 2002));
        check(m.accept(IDLE_WINDOWS, 2003));
    }
}
