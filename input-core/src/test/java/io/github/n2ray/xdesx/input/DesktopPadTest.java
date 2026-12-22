package io.github.n2ray.xdesx.input;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

import java.util.Arrays;
import org.junit.Test;

/** Phone pad only. gestures.json exercises the receiver's independent mapping. */
public class DesktopPadTest {
    private final Tuning tuning = new Tuning();
    private final Recorder rec = new Recorder();
    private final FakeScheduler clock = new FakeScheduler();
    private final Touchpad pad;
    private final Touches e = new Touches();
    private int count;
    private long time;
    private float x, y;

    public DesktopPadTest() {
        tuning.desktopPad = tuning.systemPointerAcceleration = true;
        tuning.density = 2;
        pad = new Touchpad(tuning, clock, rec);
    }

    private void send(int action, int index) {
        clock.advance(time += 10);
        e.set(action, index, time);
        for (int i = 0; i < count; i++) e.pointer(i, (x + 25 * i) * tuning.density, y * tuning.density);
        pad.onTouch(e);
    }

    private void land(int n) {
        while (count < n) {
            count++;
            send(count == 1 ? Touches.DOWN : Touches.POINTER_DOWN, count - 1);
        }
    }

    private void move(float dx, float dy) {
        x += dx;
        y += dy;
        send(Touches.MOVE, 0);
    }

    private void lift() {
        send(count == 1 ? Touches.UP : Touches.POINTER_UP, count - 1);
        count--;
    }

    private void release() {
        while (count > 0) lift();
    }

    @Test public void slightMotionStillMiddleClicks() {
        land(3);
        move(1, -1);
        release();
        assertEquals(Arrays.asList("button 2 down", "button 2 up"), rec.raw);
    }

    @Test public void threeFingerDragIncludesFirstMotionAndNeverSwitches() {
        land(3);
        move(2, 0);
        assertTrue(rec.raw.isEmpty());
        move(2, -3);
        move(100, 0);
        lift();
        move(70, 0);
        release();
        assertEquals(Arrays.asList("button 1 down", "move 4 -3", "move 100 0", "button 1 up"), rec.raw);
    }

    @Test public void aSingleFingerAdjustingDoesNotStartADrag() {
        land(3);
        pad.onTouch(e.set(Touches.MOVE, 0, time += 10)
                .pointer(0, 0, 0).pointer(1, 50, 0).pointer(2, 160, 0));
        release();
        assertTrue(rec.raw.isEmpty());
    }

    @Test public void fourthFingerSettlesBeforeSwitchAndMayLiftFirst() {
        land(3);
        move(2, 1);
        land(4);
        move(41, 0);
        assertEquals(Arrays.asList("action switchApp 1"), rec.raw);
        move(83, 0);
        move(-85, 0);
        lift();
        move(30, 0);
        release();
        assertEquals(Arrays.asList("action switchApp 1", "action switchApp 1",
                "action switchApp -1", "action switchApp 0"), rec.raw);
    }

    @Test public void fastFourFingerFlickBelowHoldThresholdStillStepsOnce() {
        land(4);
        move(-28, 0);
        release();
        assertEquals(Arrays.asList("action switchApp -1", "action switchApp 0"), rec.raw);
    }

    @Test public void fourFingerVerticalSwipesRemainNavigationWhenAFingerLifts() {
        land(4);
        move(3, -63);
        lift();
        move(65, 0);
        release();
        land(4);
        move(0, 60);
        release();
        assertEquals(Arrays.asList("action overview 0", "action home 0"), rec.raw);
    }

    @Test public void fourthFingerDuringDragOnlyReleasesTheButton() {
        land(3);
        move(12, 0);
        land(4);
        move(100, 0);
        release();
        assertEquals(Arrays.asList("button 1 down", "move 12 0", "button 1 up"), rec.raw);
    }

    @Test public void withoutAltTwoFingersScrollHoweverLongTheyRested() {
        land(2);
        clock.advance(time += 2 * tuning.longPressMs);
        for (int i = 0; i < 10; i++) move(0, 5);
        release();
        assertTrue(rec.raw.toString(), rec.raw.stream().allMatch(s -> s.startsWith("scroll")));
        assertTrue(rec.scrollY != 0);
    }

    @Test public void withAltTwoFingersDragAtOnceAndStillTap() {
        tuning.rightDrag = true;
        land(2);
        release();
        land(2);
        move(0, 0);
        move(0, 9);
        move(12, 0);
        land(3);
        move(50, 0);
        release();
        land(2);
        move(0, 0);
        move(9, 0);
        send(Touches.CANCEL, 0);
        count = 0;
        land(3);
        move(12, 0);
        release();
        assertEquals(Arrays.asList("button 3 down", "button 3 up",
                "button 3 down", "move 12 0", "button 3 up", "button 3 down", "button 3 up", "button 1 down", "move 12 0", "button 1 up"), rec.raw);
    }

    @Test public void cancelSwitchReleasesOnceAndNextStrokeWorks() {
        land(4);
        move(-80, 0);
        send(Touches.CANCEL, 0);
        count = 0;
        pad.cancel();
        land(3);
        move(0, 12);
        release();
        assertEquals(Arrays.asList("action switchApp -1", "action switchApp 0",
                "button 1 down", "move 0 12", "button 1 up"), rec.raw);
    }

    @Test public void desktopCoastStartsOnTheNextFrameWithoutAnExtraWheelStep() {
        land(2);
        for (int i = 0; i < 10; i++) move(0, 5);
        lift();
        assertTrue(rec.raw.get(rec.raw.size() - 1).startsWith("scroll momentumBegin "));
        clock.advance(time + 16);
        assertTrue(rec.raw.get(rec.raw.size() - 1).startsWith("scroll momentum "));
    }

    @Test public void defaultDesktopTrackingStartsAtFirstDeliberateMove() {
        tuning.systemPointerAcceleration = false;
        land(3);
        move(0, 7);
        assertTrue(rec.moveY > 0);
        release();
        assertEquals(Arrays.asList("button 1 down", "move", "button 1 up"), rec.summary());
    }
}
