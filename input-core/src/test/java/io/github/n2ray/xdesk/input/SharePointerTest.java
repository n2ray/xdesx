package io.github.n2ray.xdesk.input;

import org.junit.Test;
import static org.junit.Assert.assertEquals;

public class SharePointerTest {
    @Test public void fractionalMotionSurvivesLetterboxingAndVideoResize() {
        SharePointer p = new SharePointer();
        p.place(0, 0);
        for (int i = 0; i < 100; i++) p.move(.25f, .5f, 1001, 501);
        assertEquals(25, p.pixelX(1001));
        assertEquals(50, p.pixelY(501));
        assertEquals(50, p.pixelX(2001));
        assertEquals(25, p.pixelY(251));
    }

    @Test public void absoluteMouseAndPadShareEdgesWithoutStoredOvershoot() {
        SharePointer p = new SharePointer();
        p.move(9999, -9999, 101, 51);
        assertEquals(100, p.pixelX(101));
        assertEquals(0, p.pixelY(51));
        p.move(-1, 1, 101, 51);
        assertEquals(99, p.pixelX(101));
        assertEquals(1, p.pixelY(51));
        p.place(.25f, .75f);
        p.move(1, 0, 101, 51);
        assertEquals(26, p.pixelX(101));
        assertEquals(75, p.pixelY(101));
    }
}
