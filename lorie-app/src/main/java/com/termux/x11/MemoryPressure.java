package com.termux.x11;

/** Reclaimable desktop resources only. No process eviction, forced GC or periodic memory checks. */
final class MemoryPressure {
    enum Tier { NONE, CACHES, IDLE_WINDOWS, ALL_FREE }

    // ComponentCallbacks2 levels. UI_HIDDEN (20) is a visibility change, not a severity.
    static Tier trim(int level, boolean desktopVisible) {
        if (level >= 40) return Tier.ALL_FREE;
        if (level >= 20) return desktopVisible ? Tier.NONE : Tier.IDLE_WINDOWS;
        if (level >= 15) return Tier.ALL_FREE;
        if (level >= 10) return Tier.IDLE_WINDOWS;
        return level >= 5 ? Tier.CACHES : Tier.NONE;
    }

    static Tier sample(boolean low, long available, long threshold) {
        if (low) return Tier.ALL_FREE;
        if (threshold <= 0 || available < 0) return Tier.NONE;
        if (available <= threshold) return Tier.ALL_FREE;
        long margin = available - threshold;
        if (margin <= threshold / 4) return Tier.IDLE_WINDOWS;
        return margin <= threshold / 2 ? Tier.CACHES : Tier.NONE;
    }

    static boolean trimWindow(Tier tier, boolean inactive) {
        return tier == Tier.ALL_FREE || (inactive && tier == Tier.IDLE_WINDOWS);
    }

    private long nextSample, nextTrim;
    private Tier last = Tier.NONE;

    // Launch requests come from the controller or the Linux worker. Coalesce bursts.
    synchronized boolean afterLaunch(long now) {
        if (now < nextSample) return false;
        nextSample = now + 5000;
        return true;
    }

    // Only the main thread applies a trim. An escalation may always pass through.
    boolean accept(Tier tier, long now) {
        if (tier == Tier.NONE || (now < nextTrim && tier.ordinal() <= last.ordinal())) return false;
        last = tier;
        nextTrim = now + 2000;
        return true;
    }
}
