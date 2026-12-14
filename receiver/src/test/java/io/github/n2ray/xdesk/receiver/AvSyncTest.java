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

    @Test public void movementSkipsHoldAndIdleResumesGradually() {
        AvSync sync = new AvSync();
        long now = 10_000_000_000L;
        sync.block(0, 1000000, now + 60_000_000L, now, 0);
        assertEquals(now + 8_000_000L, sync.deadline(1000000, now, 0));
        sync.block(2, 1000000, now + 60_000_000L, now, 0);
        assertEquals(0, sync.deadline(1000000, now, now - 50_000_000L));
        assertEquals(now + 5_000_000L, sync.deadline(1000000, now, now - 225_000_000L));
        assertEquals(now + 48_000_000L, sync.deadline(1000000, now, 0));
        assertEquals(0, sync.deadline(1300000, now + 300_000_000L, 0));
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
}
