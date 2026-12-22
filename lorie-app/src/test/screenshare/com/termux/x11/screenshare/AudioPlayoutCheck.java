// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;

public final class AudioPlayoutCheck {
    private static void check(boolean ok, String why) {
        if (!ok) throw new AssertionError(why);
    }

    public static void main(String[] args) {
        int unit = AudioPlayout.FRAME;
        check(AudioPlayout.PRIME_FRAMES == 16 * unit, "changed startup latency");
        for (boolean direct : new boolean[]{false, true}) {
            ByteBuffer pcm = direct ? ByteBuffer.allocateDirect(1930) : ByteBuffer.allocate(1930);
            pcm.put(0, (byte)1).put(1929, (byte)1);
            pcm.position(3).limit(1928);
            check(AudioPlayout.silent(pcm), "padding counted as audio");
            for (int i = 3; i < pcm.limit(); i++) {
                pcm.put(i, (byte)1);
                check(!AudioPlayout.silent(pcm), "sample lost at " + i);
                pcm.put(i, (byte)0);
            }
            check(pcm.position() == 3 && pcm.limit() == 1928, "PCM consumed by probe");
        }
        // A quiet start, a single right-channel tick, then the silent tail.
        ByteBuffer block = ByteBuffer.allocateDirect(unit * 4);
        long written = 0;
        for (int i = -100; i < 16; i++) {
            block.put(2, (byte)(i == 0 ? 1 : 0));
            if (!AudioPlayout.skipInitial(block, written, 0)) written += block.remaining();
            check(written == Math.max(0, i + 1) * unit * 4L, "wrong startup at " + i);
        }
        check(written / 4 == AudioPlayout.PRIME_FRAMES, "short sound did not prime");
        check(AudioPlayout.TRACK_FRAMES == 20 * unit, "changed track capacity");
        AudioPlayout.Recovery recovery = new AudioPlayout.Recovery();
        check(!recovery.active(0, 100, true), "timed polling on steady stream");
        check(recovery.active(1, 101, true) && recovery.active(1, 120, true), "short recovery");
        check(!recovery.active(1, 121, true), "unbounded recovery");
        check(recovery.active(2, 130, true) && recovery.active(3, 149, true)
                && recovery.active(3, 150, true) && !recovery.active(3, 169, true), "second stall");
        check(!recovery.active(4, 170, false) && !recovery.active(4, 171, true), "stale pause stall");
        check(recovery.active(5, 172, true) && !recovery.active(5, 173, false)
                && !recovery.active(5, 174, true), "recovery survived forwarding");
        java.util.Queue<Integer> inbox = new java.util.ArrayDeque<>();
        int wait = AudioPlayout.decoderWaitMs(true, true, false, inbox);
        check(wait > 0 && wait < AudioPlayout.POLL_MS, "unbounded codec wait");
        check(AudioPlayout.decoderWaitMs(true, true, true, inbox) == 0, "backlog delayed");
        check(AudioPlayout.decoderWaitMs(false, true, false, inbox) == 0, "priming delayed");
        check(AudioPlayout.decoderWaitMs(true, false, false, inbox) == 0, "idle wait");
        check(!AudioPlayout.feedNext(true, 10_000, inbox), "output delayed by empty network poll");
        inbox.add(1);
        check(AudioPlayout.feedNext(true, 10_000, inbox), "unnecessary output probe during burst");
        check(!AudioPlayout.feedNext(true, 20_000, inbox), "decoder backlog ignored");
        check(!AudioPlayout.feedNext(true, -1, inbox), "unexpected timestamp");
        check(AudioPlayout.feedNext(true, 0, inbox), "caught-up output");
        check(!AudioPlayout.feedNext(false, 0, inbox), "priming interrupted");
        check(AudioPlayout.decoderWaitMs(true, true, false, inbox) == 0, "queued packet delayed");
        AudioPlayout.Arrivals arrivals = new AudioPlayout.Arrivals();
        arrivals.record(65534, 1);
        arrivals.record(0, 60_000_001);
        arrivals.record(65535, 61_000_001);
        arrivals.record(1, 62_000_001);
        check(arrivals.gaps == 1 && arrivals.reordered == 1, "arrival wrap / reorder");
        check(arrivals.stalls == 1 && arrivals.lastStallMs == 60, "arrival timing");
        arrivals.record(2, 275_000_001);
        arrivals.record(3, 380_000_001);
        check(arrivals.lastStallMs == 105 && arrivals.takePeakMs() == 213, "stall peak overwritten");
        check(arrivals.takePeakMs() == 0, "stale peak");
        arrivals.resetStream();
        arrivals.record(1000, 900_000_000);
        check(arrivals.stalls == 3 && arrivals.gaps == 1, "stream change counted as loss");

        AudioPlayout.Gap gap = new AudioPlayout.Gap();
        gap.start(1000, AudioPlayout.gapWaitMs(16L * unit, 11 * unit));
        check(gap.waitForPacket(1019, 1, 0), "reorder too short");
        check(gap.waitForPacket(1020, 2, 1), "missed queued packet");
        check(!gap.waitForPacket(1020, 3, 5), "new arrivals prolonged wait");
        gap.start(2000, 0);
        check(!gap.waitForPacket(2000, 1, 0), "empty track still waiting");
        gap.start(3000, 60);
        check(!gap.waitForPacket(3001, 13, 30), "pending bound");
        check(!gap.waitForPacket(3060, 1, 0), "expired deadline");
        gap.start(4000, 20);
        for (int i = 0; i < 12; i++)
            check(gap.waitForPacket(4020, 1, 100), "queue drain");
        check(!gap.waitForPacket(4020, 1, 100), "unbounded queue drain");

        check(AudioPlayout.gapWaitMs(16L * unit, 0) == 60, "normal reorder window");
        check(AudioPlayout.gapWaitMs(16L * unit, 11 * unit) == 20, "low runway");
        check(AudioPlayout.gapWaitMs(16L * unit, 14 * unit) == 0, "starvation");
        check(AudioPlayout.gapWaitMs(16L * unit, 16 * unit) == 0, "empty track");
        check(AudioPlayout.gapWaitMs((1L << 32) + unit, -4 * unit) == 20, "head wrap");
    }
}
