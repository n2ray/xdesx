// SPDX-License-Identifier: GPL-3.0-only
package io.github.n2ray.xdesx.input;

/**
 * Touches on the picture of a mouse-only desktop that is shown whole, with nothing to pan or zoom (a Mac through
 * macOS Screen Sharing): {@link ViewportGestures}, the same ones xdesx's own desktop uses on the phone, so both feel
 * the same, reaching an absolute pointer instead of synthetic touches —
 * <ul>
 * <li>a tap clicks with the left button where it landed (a second tap within the double-tap time repeats there, so
 * the target sees the double click);</li>
 * <li>one finger dragging scrolls what is under it, with momentum after the lift;</li>
 * <li>a long press that lifts where it started is the right click, a long press that moves drags with the left
 * button (INPUT.md §3.2);</li>
 * <li>a two-finger tap is the right click, two fingers moving scroll, three fingers are left to the target.</li>
 * </ul>
 * Positions are fractions of the picture, so the sink scales them to its own pixels (the target's display mode, its
 * letterboxing and HiDPI) and nothing here changes when the video does. What a position, a button and wheel steps
 * become on the wire is the sink's own — that is the target's edge, not this class's.
 */
public final class PictureTouch implements ViewportGestures.Target {
    /** Where the gestures go: an absolute pointer and a wheel, the only things such a target understands. */
    public interface Sink {
        /** The pointer at this place of the picture: 0 to 1 across and down. */
        void position(float x, float y);
        /** X numbered, see Input.LEFT. */
        void button(int button, boolean down);
        /** Wheel steps, dy > 0 the wheel turning down; fractions add up at the sink. */
        void scroll(float dy, float dx);
    }

    private final Tuning tuning;
    private final Sink sink;
    private final ViewportGestures gestures;
    private int width = 1, height = 1;

    public PictureTouch(Tuning tuning, Scheduler clock, Sink sink) {
        this.tuning = tuning;
        this.sink = sink;
        gestures = new ViewportGestures(clock, this, tuning.density, tuning.slopDp * tuning.density,
                tuning.longPressMs, tuning.doubleTapMs);
    }

    /** The picture's size in pixels: positions come in as pixels of it and go out as fractions. */
    public void bounds(int width, int height) {
        this.width = Math.max(1, width);
        this.height = Math.max(1, height);
    }

    public boolean tapped() { return gestures.tapped(); }

    public void onTouch(Touches e) {
        gestures.onTouch(e);
    }

    /** The gesture is over, whatever it held is let go (INPUT.md §2 cancel). */
    public void cancel() {
        gestures.cancel();
    }

    // --- ViewportGestures.Target ---

    public float zoom() {
        return 1;
    }

    /** The picture is the screen's size: there is no local zoom or pan for two fingers to change. */
    public void transform(float ratio, float fromX, float fromY, float toX, float toY) { }

    public void touch(int action, float x, float y) {
        position(x, y);
        if (action == Touches.DOWN) sink.button(Input.LEFT, true);
        else if (action == Touches.UP || action == Touches.CANCEL) sink.button(Input.LEFT, false);
    }

    public boolean beginScroll(float x, float y) {
        position(x, y);
        return true;
    }

    /** Finger travel in pixels to wheel steps, the content following the finger when natural (§3.1). */
    public void scroll(float dx, float dy) {
        float sign = tuning.naturalScroll ? -1 : 1, step = tuning.scrollStepDp * tuning.density;
        sink.scroll(sign * dy / step, sign * dx / step);
    }

    public void endScroll() { }

    public boolean desktopActions() {
        return true;
    }

    public boolean canCycle() {
        return false;
    }

    public void context(float x, float y) {
        position(x, y);
        sink.button(Input.RIGHT, true);
        sink.button(Input.RIGHT, false);
    }

    public void cycle(int step) { }

    public void finishCycle(boolean cancel) { }

    private void position(float x, float y) {
        sink.position(fraction(x, width), fraction(y, height));
    }

    private static float fraction(float v, int size) {
        return Math.max(0, Math.min(1, v / Math.max(1, size - 1)));
    }
}
