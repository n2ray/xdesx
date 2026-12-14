package io.github.n2ray.xdesk.receiver;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import org.junit.Test;
import static org.junit.Assert.*;

public class AvSyncTest {
    @Test public void signedErrorAndInclusiveBoundaryUsePresentationTime() {
        AvSync sync = new AvSync();
        long now = 10_000_000_000L;
        sync.block(1, 1000000, now + 60_000_000L, now, 0);
        sync.rendered(1000000, now);
        assertEquals(0, ByteBuffer.wrap(sync.report(4)).getInt(8));
        sync.block(3, 1000000, now + 60_000_000L, now, 5);
        sync.rendered(1000000, now + 40_000_000L);
        sync.rendered(1000000, now + 90_000_000L);
        sync.rendered(Long.MAX_VALUE, now);
        sync.rendered(1000000, now + 300_000_000L);
        ByteBuffer b = ByteBuffer.wrap(sync.report(4));
        for (int x : new int[]{4, 3, 2, -5000, 25000, 30000, 1, 5}) assertEquals(x, b.getInt());
        assertEquals(0, ByteBuffer.wrap(sync.report(4)).getInt(8));
        sync.reset();
        assertEquals(0, sync.mode());
        assertEquals(0, sync.deadline(1000000, now, 0));
    }

    @Test public void separateCursorDoesNotAdvanceTheMovieClock() {
        AvSync sync = new AvSync();
        long now = 10_000_000_000L;
        sync.block(0, 1000000, now + 60_000_000L, now, 0);
        assertEquals(now + 8_000_000L, sync.deadline(1000000, now, 0));
        assertEquals(0, sync.deadline(1000000, now, now - 50_000_000L));
        assertEquals(now + 5_000_000L, sync.deadline(1000000, now, now - 225_000_000L));
        sync.block(2, 1000000, now + 60_000_000L, now, 0);
        assertEquals(now + 56_000_000L, sync.deadline(1000000, now, now));
        assertEquals(sync.deadline(1000000, now, 0), sync.deadline(1000000, now, now));
        assertEquals(0, sync.deadline(1300000, now + 300_000_000L, 0));
    }

    @Test public void residualLatenessChangesHoldButStallsCannotDriveIt() {
        AvSync sync = new AvSync();
        long now = 5_000_000_000L;
        sync.block(3, 1000000, now + 100_000_000L, now, 0);
        sync.rendered(1400000, now);
        assertEquals(56, sync.holdLimitMs());
        for (int i = 0; i < 50; i++) {
            long pts = 1000000 + i * 60000;
            sync.block(3, pts, now + 100_000_000L, now, 0);
            sync.rendered(pts, now + 50_000_000L);
            now += 60_000_000L;
        }
        assertEquals(112, sync.holdLimitMs());
        assertTrue(sync.target(44, now) < 44);
        assertEquals(44, sync.target(44, now + 300_000_000L));
        sync.reset();
        assertEquals(56, sync.holdLimitMs());
    }

    @Test public void simulatedSixtyHzPlaybackConvergesWithContinuousCursorMotion() {
        for (int lag : new int[]{30, 50, 80, 100}) {
            AvSync sync = new AvSync();
            long start = 10_000_000_000L, refresh = 16_666_667L;
            int within = 0;
            java.util.ArrayDeque<long[]> callbacks = new java.util.ArrayDeque<>();
            for (int i = 0; i < 600; i++) {
                long now = start + i * refresh, pts = now / 1000;
                long end = now + lag * 1_000_000L;
                sync.block(3, pts, end, now, 0);
                while (!callbacks.isEmpty() && callbacks.peek()[1] <= now) {
                    long[] event = callbacks.remove();
                    sync.rendered(event[0], event[1]);
                }
                long due = sync.deadline(pts, now, now);
                assertTrue(due > now && due <= now + 112_000_000L);
                long shown = now + ((due - now + refresh - 1) / refresh) * refresh;
                callbacks.add(new long[]{pts, shown});
                if (i >= 120 && Math.abs(end - shown) <= 20_000_000L) within++;
            }
            assertTrue("lag=" + lag + " hits=" + within, within >= 470);
        }
    }

    @Test public void jitterReserveHasABoundAndRecoversAfterQuiet() {
        Audio.Reserve reserve = new Audio.Reserve();
        long t = 1_000_000_000L;
        assertEquals(32, reserve.target(t, 32));
        t += 90_000_000L;
        assertEquals(56, reserve.target(t, 32));
        for (int i=0; i<1200; i++) reserve.target(t += 10_000_000L, 32);
        assertEquals(32, reserve.target(t, 32));
    }

    @Test public void rateCorrectionPreservesStereoAndRecoversSurplus() {
        assertEquals(480, Audio.adjust(480, 80, 24, false));
        assertEquals(480, Audio.adjust(480, 26, 24, true));
        assertTrue(Audio.adjust(480, 6, 24, true) > 480);
        int backlog = 75 * 48;
        for (int i = 0; i < 400; i++) backlog += Audio.adjust(480, backlog / 48, 24, true) - 480;
        assertTrue(backlog >= 24 * 48 && backlog < 34 * 48);
        ByteBuffer in = ByteBuffer.allocate(4 + 480 * 4).order(ByteOrder.LITTLE_ENDIAN);
        in.putInt(0);
        for (int i = 0; i < 480; i++) in.putShort((short)(i - 240)).putShort((short)(240 - i));
        for (int n : new int[]{471, 480, 484}) {
            ByteBuffer out = ByteBuffer.wrap(Audio.resample(in.array(), 4, 480, n, 4)).order(ByteOrder.LITTLE_ENDIAN);
            assertEquals(-240, out.getShort(0));
            assertEquals(239, out.getShort(4 * (n - 1)));
            while (out.hasRemaining()) assertEquals(0, out.getShort() + out.getShort());
        }
    }

    @Test public void linuxUsesDisplayClockAndLimitsDragHold() {
        AvSync sync = new AvSync();
        long t = 10_000_000_000L;
        sync.block(4, 1_000_000L, t + 50_000_000L, t, 0);
        assertEquals(t + 50_000_000L, sync.deadline(1_000_000L, t, 0));
        assertEquals(t + 16_000_000L, sync.deadline(1_000_000L, t, t));
        assertEquals(t + 50_000_000L, sync.deadline(1_000_000L, t, t - 250_000_000L));
        sync.block(5, 1_005_000L, t + 55_000_000L, t + 5_000_000L, 0);
        sync.rendered(1_000_000L, t + 55_000_000L);
        ByteBuffer b = ByteBuffer.wrap(sync.report(4));
        assertEquals(5, b.getInt(4));
        assertEquals(-5000, b.getInt(12));
        assertEquals(1, b.getInt(24));
        sync.block(0, 1_010_000L, t + 60_000_000L, t + 10_000_000L, 0);
        assertEquals(0, sync.deadline(1_010_000L, t + 10_000_000L, t));
    }

    @Test public void shortBurstReliefIsBoundedAndExpires() {
        Audio.Playout p = new Audio.Playout();
        int cap = 4800;
        assertEquals(480, p.fit(480, 4320, cap, 48000, 0, 1));
        assertEquals(470, p.fit(480, 4330, cap, 48000, 0, 2));
        assertEquals(0, p.fit(480, 4700, cap, 48000, 0, 3));
        assertEquals(480, p.fit(480, 4700, cap, 48000, 1, 4));
        assertEquals(0, p.fit(480, 5300, cap, 48000, 1, 5));
        assertEquals(0, p.fit(480, 4700, cap, 48000, 1, 500_000_005L));
        p.reset();
        assertEquals(0, p.fit(480, 4700, cap, 48000, 5, 500_000_006L));
    }
}
