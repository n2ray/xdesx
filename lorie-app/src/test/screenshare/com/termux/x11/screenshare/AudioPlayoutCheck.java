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
        AudioPlayout.Arrivals arrivals = new AudioPlayout.Arrivals();
        arrivals.record(65534, 1);
        arrivals.record(0, 60_000_001);
        arrivals.record(65535, 61_000_001);
        arrivals.record(1, 62_000_001);
        check(arrivals.gaps == 1 && arrivals.reordered == 1, "arrival wrap / reorder");
        check(arrivals.stalls == 1 && arrivals.lastStallMs == 60, "arrival timing");
        arrivals.resetStream();
        arrivals.record(1000, 900_000_000);
        check(arrivals.stalls == 1 && arrivals.gaps == 1, "stream change counted as loss");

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
