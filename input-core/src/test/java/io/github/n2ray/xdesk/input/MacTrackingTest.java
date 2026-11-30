package io.github.n2ray.xdesk.input;

import org.junit.Test;
import static org.junit.Assert.*;

public class MacTrackingTest {
    @Test public void logicalPointGainMatchesPublishedM1ProExport() {
        // Golden values independently evaluated with upstream cursor_speed, tracking .875.
        double[] mmPerSecond = {1, 15, 40, 100, 254, 400, 800, 1100};
        double[] expected = {.576828, .756593, 1.078505, 1.855812, 3.881389, 5.660754, 7.460997, 7.526993};
        for (int i = 0; i < expected.length; i++) {
            double dpPerMs = mmPerSecond[i] * 160 / 25.4 / 1000;
            assertEquals(expected[i], MacTracking.gain(dpPerMs), .00001);
        }
    }

    private int stroke(float density, float xdpi, int period, boolean system) {
        Tuning t = new Tuning();
        t.density = density;
        t.macTracking = t.desktopPad = true;
        t.systemPointerAcceleration = system;
        t.physicalX = density * 160 / xdpi;
        Recorder out = new Recorder();
        Touchpad pad = new Touchpad(t, new FakeScheduler(), out);
        Touches frame = new Touches();
        pad.onTouch(frame.set(Touches.DOWN,0,0).pointer(0,0,0));
        int start = 0;
        for (int ms = period; ms <= 800; ms += period) {
            pad.onTouch(frame.set(Touches.MOVE,0,ms).pointer(0,ms * xdpi / 160,0));
            if (ms == 400) start = out.moveX;
        }
        return out.moveX - start;
    }

    @Test public void physicalTrackingIgnoresLogicalDisplayDensityAndReportRate() {
        int expected = Math.round(400 * MacTracking.gain(1));
        assertEquals(expected, stroke(1,160,4,false), 1);
        assertEquals(expected, stroke(3,480,8,false), 1);
        assertEquals(expected, stroke(2.5f,400,16,false), 1);
        assertEquals(400, stroke(2.5f,400,16,true)); // UHID's own accelerator owns the curve.
    }

    @Test public void releaseDoesNotRestartAStationaryScroll() {
        Velocity velocity = new Velocity();
        for (int ms=0; ms<=48; ms+=8) velocity.add(ms,ms*1.5f,0);
        velocity.atRelease(50,75,0);
        assertEquals(1500,velocity.x(),1);
        velocity.atRelease(130,75,0);
        assertEquals(0,velocity.x(),0);
        for (int ms=136; ms<=232; ms+=8) velocity.add(ms,75,0);
        velocity.atRelease(233,75,0);
        assertEquals(0,velocity.x(),0);
    }

    @Test public void coastDistanceIsIndependentOfFrameRateAndSkipsStalledCallbacks() {
        ScrollMomentum a=new ScrollMomentum(), b=new ScrollMomentum();
        assertTrue(a.start(0,900,1,true));
        assertTrue(b.start(0,900,1,true));
        double fine=0,coarse=0;
        for(int i=0;i<12;i++){assertTrue(a.advance(.008,1));fine+=a.stepY(.008);}
        for(int i=0;i<6;i++){assertTrue(b.advance(.016,1));coarse+=b.stepY(.016);}
        assertEquals(fine,coarse,1e-8);
        assertFalse(a.advance(.5,1));
    }
}
