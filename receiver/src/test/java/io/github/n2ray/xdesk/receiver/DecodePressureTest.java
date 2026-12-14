package io.github.n2ray.xdesk.receiver;

import org.junit.Test;
import static org.junit.Assert.*;

public class DecodePressureTest {
    @Test public void waitForSustainedLagAndFreshKeyThenResyncOnlyOnce() {
        DecodePressure p = new DecodePressure();
        for (int i = 0; i < 23; i++) p.output(150_000_000L);
        assertFalse(p.requestKey());
        p.output(150_000_000L);
        assertTrue(p.requestKey());
        assertFalse(p.requestKey());
        assertTrue(p.resyncAtKey());
        for (int i = 0; i < 60; i++) p.output(150_000_000L);
        assertFalse(p.requestKey());
        assertFalse(p.resyncAtKey());
    }

    @Test public void cancelWhenOutputCatchesUpBeforeKey() {
        DecodePressure p = new DecodePressure();
        for (int i = 0; i < 24; i++) p.output(150_000_000L);
        assertTrue(p.requestKey());
        p.output(40_000_000L);
        assertFalse(p.resyncAtKey());
        assertFalse(p.requestKey());
    }
}
