package com.termux.x11;

import java.util.concurrent.locks.LockSupport;

/** Opus packets carry 5 ms of audio. Smooth TCP catch-up without making
 * ordinary reads wait or moving the playback clock after every late wake. */
final class AudioPacer {
    private long last;

    long delay(long now) {
        return last == 0 ? 0 : Math.max(0, 4_000_000L - (now - last));
    }

    void sent(long now) { last = now; }

    void pace() {
        long now = System.nanoTime();
        long wait = delay(now);
        if (wait > 0) LockSupport.parkNanos(wait);
        sent(wait > 0 ? System.nanoTime() : now);
    }
}
