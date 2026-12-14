package io.github.n2ray.xdesk.receiver;

import org.junit.Test;
import static org.junit.Assert.*;

public class DecodePressureTest {
    @Test public void requestsAtSustainedLagAndResyncsAgainOnlyAfterCooldown() {
        DecodePressure p = new DecodePressure();
        for (int i = 0; i < 7; i++) p.output(75_000_000L, 3);
        assertFalse(p.requestKey(1, 4));
        p.output(75_000_000L, 3);
        assertTrue(p.requestKey(2, 4));
        assertFalse(p.requestKey(3, 4));
        assertTrue(p.requestKey(650_000_002L, 4));
        assertTrue(p.resyncAtKey(700_000_000L));
        for (int i = 0; i < 3; i++) p.output(150_000_000L, 4);
        assertFalse(p.requestKey(3_699_999_999L, 7));
        assertFalse(p.resyncAtKey(3_699_999_999L));
        assertTrue(p.requestKey(3_700_000_000L, 4));
        assertTrue(p.resyncAtKey(3_700_000_001L));
    }

    @Test public void cancelWhenOutputCatchesUpBeforeKey() {
        DecodePressure p = new DecodePressure();
        for (int i = 0; i < 3; i++) p.output(150_000_000L, 4);
        assertTrue(p.requestKey(1, 4));
        p.output(40_000_000L, 2);
        assertFalse(p.resyncAtKey(2));
        assertFalse(p.requestKey(3, 2));
    }

    @Test public void sparseDesktopAndNormal60HzDoNotReset() {
        DecodePressure p = new DecodePressure();
        for (int i = 1; i < 200; i++) {
            p.output(450_000_000L, 1);
            p.output(38_000_000L, 3);
            assertFalse(p.requestKey(i, 3));
        }
    }

    @Test public void boundInputsAndWaitForIndependentPicture() {
        DecodePressure p = new DecodePressure();
        assertFalse(p.shed(1, 10));
        assertTrue(p.requestKey(2, 6));
        assertFalse(p.shed(3, 9));
        assertTrue(p.shed(4, 10));
        assertTrue(p.resyncAtKey(5));
        assertFalse(p.shed(6, 12));
        assertFalse(p.resyncAtKey(7));
    }

    @Test public void staticTailIsBoundedAndStopsWhenShown() {
        DecodePressure.Tail tail = new DecodePressure.Tail();
        assertFalse(tail.refresh(0, 1));
        tail.delta(4, 1);
        assertFalse(tail.refresh(3, 100_000_000));
        assertTrue(tail.refresh(3, 100_000_001));
        assertFalse(tail.refresh(3, 650_000_000));
        assertTrue(tail.refresh(3, 650_000_001));
        assertFalse(tail.refresh(3, 2_000_000_000L));
        tail.delta(8, 2_100_000_000L);
        assertFalse(tail.refresh(8, 2_300_000_000L));
    }
}
