package io.github.n2ray.xdesk.receiver;

/** Output publishes sustained delay. Only the input owner requests/commits a resync. */
final class DecodePressure {
    private int slow;
    private volatile boolean behind;
    private boolean requested, flushed;

    void output(long latencyNs) {
        if (latencyNs > 100_000_000L) {
            if (slow < 24) slow++;
            if (slow == 24) behind = true;
        } else {
            slow = 0;
            if (latencyNs < 65_000_000L) behind = false;
        }
    }

    boolean requestKey() {
        if (flushed || requested || !behind) return false;
        requested = true;
        return true;
    }

    boolean resyncAtKey() {
        if (flushed || !requested) return false;
        requested = false;
        if (!behind) return false;
        flushed = true;
        return true;
    }
}
