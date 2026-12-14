package io.github.n2ray.xdesk.receiver;

/** Input and output have separate owners. Count outstanding pictures, not idle wall time alone. */
final class DecodePressure {
    private int slow, deep;
    private boolean behind, requested;
    private long nextRequestNs, lastFlushNs;
    private static final long COOLDOWN_NS = 3_000_000_000L;

    synchronized void output(long latencyNs, long pending) {
        // A sparse Mac stream may leave one or two pictures in a reordering decoder.
        // Clearing it repeatedly on a still desktop would make latency worse.
        if (pending >= 3 && latencyNs >= 65_000_000L) {
            slow = Math.min(8, slow + (latencyNs >= 140_000_000L ? 3 : 1));
            if (slow == 8) behind = true;
        } else {
            slow = 0;
            if (pending <= 2 || latencyNs < 48_000_000L) behind = false;
        }
    }

    private boolean cooling(long now) {
        return lastFlushNs != 0 && now - lastFlushNs < COOLDOWN_NS;
    }

    synchronized boolean requestKey(long now, long pending) {
        if (cooling(now)) return false;
        // An IDR or a short burst can fill the input queue while output is healthy.
        // Never skip an encoded reference just because the decoder has accepted it.
        deep = pending >= 8 ? Math.min(4, deep + 1) : 0;
        if (deep == 4) behind = true;
        if (!behind || (requested && now < nextRequestNs)) return false;
        requested = true;
        nextRequestNs = now + 650_000_000L;
        return true;
    }

    synchronized boolean resyncAtKey(long now, long pending) {
        if (!requested) return false;
        requested = false;
        if (pending < 3) {
            behind = false;
            slow = deep = 0;
        }
        if (!behind || cooling(now)) return false;
        behind = false;
        slow = deep = 0;
        lastFlushNs = now;
        return true;
    }

    // Only delta pictures arm this timer. A refresh IDR must never start another FIR loop.
    static final class Tail {
        private long wanted, due;
        private int attempts;
        private long nextAllowed;
        synchronized void delta(long number, long now) {
            wanted = number;
            due = now + 100_000_000L;
            attempts = 0;
        }
        synchronized boolean refresh(long completed, long now) {
            if (completed >= wanted || now < due || now < nextAllowed || attempts >= 2) return false;
            attempts++;
            nextAllowed = due = now + 550_000_000L;
            return true;
        }
    }
}
