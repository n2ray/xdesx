package io.github.n2ray.xdesk.input;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import org.junit.Test;
import static org.junit.Assert.*;

/**
 * What a touch on the Mac's picture becomes on the way to the Mac (PictureTouch): the phone viewport's gestures with
 * an absolute pointer at the far end, in fractions of the picture. Synthetic MotionEvents do not exist on a JVM, so
 * the touches go in as Touches — the same sequences the phone's own surface hands the engine.
 */
public class PictureTouchTest {
    private static final class Mac implements PictureTouch.Sink {
        final List<String> events = new ArrayList<>();
        float scrollX, scrollY;
        private float atX = -1, atY;

        @Override public void position(float x, float y) {
            if (x == atX && y == atY) return;   // the pointer is where it was: nothing to say
            atX = x;
            atY = y;
            events.add(String.format(Locale.ROOT, "move %.2f %.2f", x, y));
        }

        @Override public void button(int button, boolean down) {
            events.add((down ? "press " : "release ") + button);
        }

        @Override public void scroll(float dy, float dx) {
            scrollX += dx;
            scrollY += dy;
        }

        /** A press right before its release is one click, as the Mac sees it. */
        String summary() {
            List<String> out = new ArrayList<>();
            for (int i = 0; i < events.size(); i++) {
                String e = events.get(i);
                if (e.startsWith("press ") && i + 1 < events.size()
                        && events.get(i + 1).equals("release " + e.substring(6))) {
                    out.add("click " + e.substring(6));
                    i++;
                    continue;
                }
                out.add(e);
            }
            return String.join(", ", out);
        }
    }

    private final FakeScheduler clock = new FakeScheduler();
    private final Tuning tuning = new Tuning();
    private final Mac mac = new Mac();
    private final PictureTouch picture = new PictureTouch(tuning, clock, mac);

    public PictureTouchTest() {
        // A 1000x500 picture (a Mac's frame buffer), the whole picture the touched surface
        picture.bounds(1000, 500);
    }

    private void e(long ms, int action, int index, float... xy) {
        clock.advance(ms);
        Touches t = new Touches().set(action, index, ms);
        for (int i = 0; i < xy.length; i += 2) t.pointer(i / 2, xy[i], xy[i + 1]);
        picture.onTouch(t);
    }

    /** A tap: the pointer goes where it landed, the left button clicks there, nothing scrolls. */
    @Test public void tapClicksWhereItLanded() {
        e(0, Touches.DOWN, 0, 500, 250);
        e(70, Touches.UP, 0, 500, 250);
        assertEquals("move 0.50 0.50, click 1", mac.summary());
        assertEquals(0, mac.scrollY, 0);
    }

    /** A second tap within the double-tap time is a double click at the first tap's place (the finger wobbled). */
    @Test public void doubleTapRepeatsTheFirstTapsPoint() {
        e(0, Touches.DOWN, 0, 500, 250);
        e(60, Touches.UP, 0, 500, 250);
        e(120, Touches.DOWN, 0, 506, 253);
        e(170, Touches.UP, 0, 506, 253);
        assertEquals("move 0.50 0.50, click 1, click 1", mac.summary());
    }

    /**
     * INPUT.md §3.2: a long press that lifts where it started is the right click — the left button never goes down,
     * or the Mac would see a click with a menu behind it.
     */
    @Test public void longPressThatLiftsIsTheRightClick() {
        e(0, Touches.DOWN, 0, 300, 100);
        e(600, Touches.UP, 0, 302, 101);
        assertEquals("move 0.30 0.20, click 3", mac.summary());
    }

    /** A long press that moves drags: the left button goes down at the anchor and follows the finger until it lifts. */
    @Test public void longPressThatMovesDrags() {
        e(0, Touches.DOWN, 0, 300, 250);
        e(600, Touches.MOVE, 0, 340, 250);
        e(620, Touches.MOVE, 0, 400, 260);
        e(640, Touches.UP, 0, 400, 260);
        assertEquals("move 0.30 0.50, press 1, move 0.34 0.50, move 0.40 0.52, release 1", mac.summary());
        assertEquals(0, mac.scrollY, 0);
    }

    /** A drag cut off by the system lets go of the button where it is: a window left held would follow the pointer. */
    @Test public void cancelReleasesTheDrag() {
        e(0, Touches.DOWN, 0, 300, 250);
        e(600, Touches.MOVE, 0, 340, 250);
        picture.cancel();
        assertEquals("move 0.30 0.50, press 1, move 0.34 0.50, release 1", mac.summary());
    }

    /** One finger dragging scrolls what is under it: natural, so the content follows the finger, in wheel steps. */
    @Test public void oneFingerDragScrollsWithMomentum() {
        e(0, Touches.DOWN, 0, 200, 100);
        e(16, Touches.MOVE, 0, 200, 128);
        e(32, Touches.MOVE, 0, 200, 156);
        e(48, Touches.UP, 0, 200, 184);
        float atLift = mac.scrollY;
        assertEquals(-3, atLift, .01f);   // 84 px of finger, one step each 28 dp: the content follows it
        clock.advance(300);
        assertTrue("and it coasts on", mac.scrollY < atLift - 0.1f);
        assertEquals(0, mac.scrollX, 0);
    }

    /** The old wheel direction when natural scrolling is off. */
    @Test public void traditionalScrollFollowsTheOldWheelDirection() {
        tuning.naturalScroll = false;
        e(0, Touches.DOWN, 0, 200, 100);
        e(16, Touches.MOVE, 0, 200, 128);
        e(32, Touches.MOVE, 0, 200, 156);
        e(48, Touches.UP, 0, 200, 184);
        assertEquals(3, mac.scrollY, .01f);
    }

    /** A drag this way or that scrolls that way: a left-right drag is a horizontal wheel. */
    @Test public void oneFingerDragAcrossScrollsSideways() {
        e(0, Touches.DOWN, 0, 100, 250);
        e(16, Touches.MOVE, 0, 128, 250);
        e(32, Touches.MOVE, 0, 156, 250);
        e(48, Touches.UP, 0, 156, 250);
        assertEquals(0, mac.scrollY, 0);
        assertEquals(-2, mac.scrollX, .01f);
    }

    /** Two fingers that tap: the right click, at the middle of the two, where the Mac clicks. */
    @Test public void twoFingerTapIsTheRightClick() {
        e(0, Touches.DOWN, 0, 200, 250);
        e(10, Touches.POINTER_DOWN, 1, 200, 250, 600, 250);
        e(60, Touches.POINTER_UP, 1, 200, 250, 600, 250);
        e(70, Touches.UP, 0, 200, 250);
        assertEquals("move 0.40 0.50, click 3", mac.summary());
    }

    /** Two fingers moving together scroll; three fingers ask for nothing (there is no switcher on a Mac). */
    @Test public void twoFingersScrollAndThreeDoNothing() {
        e(0, Touches.DOWN, 0, 200, 100);
        e(10, Touches.POINTER_DOWN, 1, 200, 100, 200, 300);
        e(26, Touches.MOVE, 0, 200, 128, 200, 328);
        e(42, Touches.MOVE, 0, 200, 156, 200, 356);
        e(58, Touches.POINTER_UP, 1, 200, 156, 200, 356);
        e(64, Touches.UP, 0, 200, 156);
        assertTrue("down the fingers, up the content", mac.scrollY < -0.9f);

        clock.advance(5000);   // the coast after that lift is over
        mac.events.clear();
        mac.scrollX = mac.scrollY = 0;
        e(6000, Touches.DOWN, 0, 200, 250);
        e(6010, Touches.POINTER_DOWN, 1, 200, 250, 300, 250);
        e(6020, Touches.POINTER_DOWN, 2, 200, 250, 300, 250, 400, 250);
        e(6040, Touches.MOVE, 0, 260, 250, 360, 250, 460, 250);
        e(6060, Touches.POINTER_UP, 2, 260, 250, 360, 250, 460, 250);
        e(6070, Touches.POINTER_UP, 1, 260, 250, 360, 250);
        e(6080, Touches.UP, 0, 260, 250);
        assertEquals("", mac.summary());
        assertEquals(0, mac.scrollY, 0);
    }

    /** The picture's own size: a fraction of it, so the Mac's video size and its letterbox do not move the pointer. */
    @Test public void positionsAreFractionsOfThePicture() {
        picture.bounds(3016, 1440);
        e(0, Touches.DOWN, 0, 1508, 720);
        e(60, Touches.UP, 0, 1508, 720);
        assertEquals("move 0.50 0.50, click 1", mac.summary());
        mac.events.clear();
        e(1000, Touches.DOWN, 0, 5000, -4000);   // a finger past the edge: the pointer stops at it
        e(1060, Touches.UP, 0, 5000, -4000);
        assertEquals("move 1.00 0.00, click 1", mac.summary());
    }

    /**
     * The Mac's own edge (ScreenShareInput): at 36 points a notch, a finger's step, a wheel's step and a momentum
     * frame all arrive as the same points, and a part of a notch waits for the rest instead of being lost.
     */
    @Test public void oneNotchIsTheSameDistanceWhicheverWayItCame() {
        WheelPoints points = new WheelPoints(36);
        int[] sent = {0};
        PictureTouch touch = new PictureTouch(tuning, clock, new PictureTouch.Sink() {
            public void position(float x, float y) { }
            public void button(int button, boolean down) { }
            public void scroll(float dy, float dx) {
                if (points.add(dx, dy)) sent[0] += points.y() + points.x();
            }
        });
        touch.bounds(1000, 500);
        // One finger's step: 28 dp, the engine's travel for a wheel step, is one notch
        touch.onTouch(new Touches().set(Touches.DOWN, 0, 0).pointer(0, 100, 100));
        touch.onTouch(new Touches().set(Touches.MOVE, 0, 16).pointer(0, 100, 128));
        touch.onTouch(new Touches().set(Touches.UP, 0, 32).pointer(0, 100, 128));
        touch.cancel();
        assertEquals(-36, sent[0]);
        // Points are fine, not notches: a quarter of a notch goes at once, and less than one point waits
        assertTrue(points.add(0, -.25f));
        assertEquals(-9, points.y());
        assertFalse(points.add(0, -.001f));
    }
}
