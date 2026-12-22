// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;
import java.util.Queue;

/** Local AAC-ELD playout. A 480-frame access unit is 10 ms at 48 kHz. */
final class AudioPlayout {
    private AudioPlayout() {}

    static final int RATE = 48000, FRAME = 480;
    static final int PRIME_FRAMES = RATE * 16 / 100;
    static final int POLL_MS = 10;
    static final int TRACK_FRAMES = PRIME_FRAMES + 4 * FRAME;

    static final int REORDER_MS = 60;
    static final int MAX_GAP = 12;
    // Leave one input polling interval and two units for the decoder and mixer.
    private static final int RESERVE_MS = 30;

    // Limit timed codec dequeues to one track of audio after a reader
    // stall. Use the submitted AU count, not a timer or another wakeup.
    static final class Recovery {
        private long seenStalls, until;
        boolean active(long stalls, long submitted, boolean playing) {
            if (!playing) {
                seenStalls = stalls;
                until = 0;
            } else if (seenStalls != stalls) {
                seenStalls = stalls;
                until = submitted + TRACK_FRAMES / FRAME;
            }
            return submitted < until;
        }
    }

    // A decoder finishing just after a zero-timeout dequeue should not have
    // to wait a whole network poll. Spend part of that poll on the codec,
    // once per input batch, only when there is no other work to submit.
    static int decoderWaitMs(boolean recovering, boolean submitted, boolean pending, Queue<?> inbox) {
        return recovering && submitted && !pending && inbox.isEmpty() ? 2 : 0;
    }

    // With at most one AU left in the codec, let a queued packet run
    // before probing output again. This worker alone consumes the FIFO,
    // so the next poll cannot sleep. Always drain a larger decoder backlog.
    static boolean feedNext(boolean recovering, long behindUs, Queue<?> inbox) {
        // Timestamps resynchronize after a skipped or empty codec input.
        return recovering && behindUs >= 0 && behindUs <= FRAME * 1_000_000L / RATE
                && !inbox.isEmpty();
    }

    // AudioTrack exposes a wrapping 32-bit playback head. The difference is
    // bounded by the track capacity even when the head has just wrapped.
    static int gapWaitMs(long writtenFrames, int head) {
        int ready = (int)writtenFrames - head;
        if (ready <= 0) return 0;
        return Math.min(REORDER_MS, Math.max(0, ready / (RATE / 1000) - RESERVE_MS));
    }

    // One deadline per missing run. At expiry inspect only packets already
    // queued, never keep extending the wait because new packets keep arriving.
    static final class Gap {
        private long deadline;
        private int queued;
        boolean active;

        void start(long now, int waitMs) {
            deadline = now + waitMs;
            queued = -1;
            active = true;
        }

        boolean waitForPacket(long now, int pending, int available) {
            if (pending > MAX_GAP) return false;
            if (now < deadline) return true;
            if (queued < 0) queued = Math.min(available, MAX_GAP);
            if (queued == 0 || available == 0) return false;
            queued--;
            return true;
        }
    }

    // A single UDP reader observes sequence jumps before the queue or SRTP.
    // Diagnostic only: a jump can still be resolved by a reordered arrival.
    static final class Arrivals {
        private int high = -1;
        private long previousNs;
        volatile long gaps, reordered, stalls, lastStallMs;
        private long peakMs;

        // Only on a stall (not on every packet) and once per report.
        private synchronized void peak(long ms) {
            peakMs = Math.max(peakMs, ms);
        }

        synchronized long takePeakMs() {
            long result = peakMs;
            peakMs = 0;
            return result;
        }

        void resetStream() {
            high = -1;
            previousNs = 0;
        }

        void record(int sequence, long timeNs) {
            int advance = (short)(sequence - high);
            if (high == -1) high = sequence;
            else if (advance > 0) {
                if (advance > 1) gaps += advance - 1;
                high = sequence;
            } else reordered++;
            if (previousNs != 0 && timeNs - previousNs >= 60_000_000L) {
                lastStallMs = (timeNs - previousNs) / 1_000_000L;
                peak(lastStallMs);
                stalls++;
            }
            previousNs = timeNs;
        }
    }

    static boolean skipInitial(ByteBuffer pcm, long written, long quietSince) {
        return written == 0 && quietSince == 0 && silent(pcm);
    }

    // Before the first real PCM, skip only digital zero. A level threshold or
    // sparse sampling here could lose a quiet onset or a right-channel click.
    static boolean silent(ByteBuffer pcm) {
        int i = pcm.position(), end = pcm.limit();
        for (; i <= end - 8; i += 8) if (pcm.getLong(i) != 0) return false;
        for (; i < end; i++) if (pcm.get(i) != 0) return false;
        return true;
    }
}
