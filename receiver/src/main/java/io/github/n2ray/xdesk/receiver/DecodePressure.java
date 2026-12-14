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
        private long wanted, due, previous, lastRequest;
        private int attempts, motion;

        synchronized void delta(long number, long now) {
            // An IDR from the Mac may be followed by a few deltas. They are still
            // part of the same quiet tail, not permission for two more FIRs.
            long gap = now - previous;
            motion = previous != 0 && gap <= 65_000_000L ? Math.min(8, motion + 1) : 1;
            if (motion == 8 || gap >= 4_000_000_000L) attempts = 0;
            previous = now;
            wanted = number;
            // Short interruptions during sustained motion usually heal without
            // an expensive IDR. Preserve quick response to a single desktop action.
            due = now + (motion == 8 ? 180_000_000L : 100_000_000L);
        }

        synchronized boolean refresh(long completed, long now) {
            if (completed >= wanted || now < due) return false;
            if (lastRequest != 0 && now - lastRequest < 550_000_000L) return false;
            if (attempts == 2) {
                // One more chance only for a newer action after a long backoff.
                if (previous <= lastRequest || now - lastRequest < 4_000_000_000L) return false;
            } else attempts++;
            lastRequest = now;
            return true;
        }
    }
}
