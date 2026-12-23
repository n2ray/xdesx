// SPDX-License-Identifier: GPL-3.0-only
package io.github.n2ray.xdesx.input;

/** Direct manipulation of the phone's desktop viewport. Gesture coordinates are phone view pixels. */
public final class ViewportGestures {
    public interface Target {
        float zoom();
        void transform(float ratio, float fromX, float fromY, float toX, float toY);
        void touch(int action, float x, float y);
        boolean beginScroll(float x, float y);
        // Only the local phone supplies desktop decorations. Never wait for the X server.
        default int fingerTarget() { return 0; }
        default boolean fingerPress(boolean drag, float x, float y) { return false; }
        void scroll(float dx, float dy);
        void endScroll();
        boolean desktopActions();
        boolean canCycle();
        void context(float x, float y);
        void cycle(int step);
        void finishCycle(boolean cancel);
    }

    // Also used by the X server's direct-touch hit test.
    public static final int EDGE_X=1, EDGE_Y=2, CORNER=3, TITLE=4, BUTTON=5, CONTROL=6;
    private enum Mode { IDLE, ONE, HOLD, DRAG, SCROLL, PAIR, PAIR_SCROLL, PAN, PINCH, THREE, TAIL }
    private final Scheduler clock;
    private final Target target;
    private final float density, slop;
    private final long longPressMs, doubleTapMs;
    private final Velocity velocity = new Velocity();
    private final ScrollMomentum momentum = new ScrollMomentum();
    private final int[] ids = new int[3];
    private final float[] startX = new float[3], startY = new float[3];
    private Mode mode = Mode.IDLE;
    private float anchorX, anchorY, lastX, lastY, initialSpan, lastSpan;
    private float queuedX, queuedY, clickX, clickY, tailX, tailY;
    private long firstDown, previousClick = -1, frameTime;
    private boolean rightTap, brakeTap, scrolling, coast, frameScheduled, cycleOpen;
    private int cycleIndex;
    private final Runnable hold = this::held;
    private final Runnable frame = this::drawFrame;

    public ViewportGestures(Scheduler clock, Target target, float density, float slop, long longPressMs, long doubleTapMs) {
        this.clock = clock;
        this.target = target;
        this.density = density;
        this.slop = slop;
        this.longPressMs = longPressMs;
        this.doubleTapMs = doubleTapMs;
    }

    public void cancel() {
        clock.cancel(hold);
        if (mode == Mode.DRAG) target.touch(Touches.CANCEL, lastX, lastY);
        if (cycleOpen) target.finishCycle(true);
        cycleOpen = rightTap = false;
        previousClick = -1;
        closeScroll(false);
        mode = Mode.IDLE;
    }

    /**
     * The long press has lasted (INPUT.md §3.2): no button goes down yet. Moving from here drags with the left
     * button; lifting it where it is, is the right click.
     */
    private void held() {
        if (mode != Mode.ONE) return;
        mode = Mode.HOLD;
        previousClick = -1;
    }

    private void startDrag() {
        if (mode != Mode.ONE && mode != Mode.HOLD) return;
        mode = Mode.DRAG;
        previousClick = -1;
        target.touch(Touches.DOWN, anchorX, anchorY);
    }

    /** The right click of a long press, or the one click the target has for an app that takes touches. */
    private void longPressed() {
        if (target.desktopActions()) target.context(anchorX, anchorY);
        else {
            target.touch(Touches.DOWN, anchorX, anchorY);
            target.touch(Touches.UP, anchorX, anchorY);
        }
        previousClick = -1;
    }

    private void flush() {
        if (queuedX != 0 || queuedY != 0) target.scroll(queuedX, queuedY);
        queuedX = queuedY = 0;
    }

    private void closeScroll(boolean deliverPending) {
        clock.cancel(frame);
        frameScheduled = false;
        if (deliverPending) flush();
        queuedX = queuedY = 0;
        coast = false;
        momentum.clear();
        if (scrolling) target.endScroll();
        scrolling = false;
    }

    private void requestFrame() {
        if (!frameScheduled) {
            frameScheduled = true;
            clock.post(frame, 16);
        }
    }

    private void drawFrame() {
        frameScheduled = false;
        flush();
        if (!coast) return;
        long now = clock.now();
        double dt = (now - frameTime) / 1000.0;
        if (!momentum.advance(dt, density)) {
            closeScroll(false);
            return;
        }
        target.scroll((float) momentum.stepX(dt), (float) momentum.stepY(dt));
        frameTime = now;
        requestFrame();
    }

    private void releaseScroll(long time) {
        flush();
        velocity.atRelease(time, lastX, lastY);
        coast = momentum.start(velocity.x(), velocity.y(), density, true);
        if (coast) {
            clock.cancel(frame);
            frameScheduled = false;
            frameTime = clock.now();
            requestFrame();
        } else closeScroll(false);
    }

    private void anchor(float x, float y, long time) {
        lastX = anchorX = x;
        lastY = anchorY = y;
        velocity.clear();
        velocity.add(time, x, y);
    }

    private void scrollTo(float x, float y) {
        queuedX += x - lastX;
        queuedY += y - lastY;
        requestFrame();
    }

    private boolean tapped, decoration;
    public boolean draggingDecoration() { return decoration && mode==Mode.DRAG; }

    /** Only the last sample, never the end of a drag or a tap that stopped a fling. */
    public boolean tapped() { return tapped; }

    public void onTouch(Touches e) {
        tapped = false;
        if (e.action == Touches.CANCEL || e.count == 0) { cancel(); return; }
        if (e.action == Touches.DOWN) {
            boolean stopOnly = coast;
            if (mode != Mode.IDLE) cancel();
            closeScroll(false);
            brakeTap = stopOnly;
            mode = Mode.ONE;
            decoration=false;
            firstDown = e.time;
            anchor(e.x[0], e.y[0], e.time);
            ids[0] = e.id[0];
            clock.post(hold, longPressMs);
            return;
        }
        if (mode == Mode.IDLE) return;
        if (e.action == Touches.POINTER_DOWN) {
            addFinger(e);
            return;
        }
        if (mode == Mode.TAIL) {
            if (rightTap && Math.hypot(e.x[0]-tailX, e.y[0]-tailY) > slop) rightTap = false;
            if (e.action == Touches.UP) {
                if (rightTap && e.time-firstDown <= doubleTapMs && target.desktopActions())
                    target.context(anchorX, anchorY);
                if (scrolling) releaseScroll(e.time);
                rightTap = false;
                mode = Mode.IDLE;
            }
            return;
        }
        if (mode == Mode.THREE) {
            if (e.count == 3) moveThree(e);
            if (e.action == Touches.POINTER_UP || e.action == Touches.UP) {
                if (cycleOpen) target.finishCycle(cycleIndex == 0 || !target.canCycle());
                cycleOpen = false;
                mode = e.action == Touches.UP ? Mode.IDLE : Mode.TAIL;
            }
            return;
        }
        if (mode == Mode.ONE || mode == Mode.HOLD || mode == Mode.DRAG || mode == Mode.SCROLL) one(e);
        else pair(e);
    }

    private int find(Touches e, int id) {
        for (int i=0; i<e.count; i++) if (e.id[i] == id) return i;
        return -1;
    }

    private void addFinger(Touches e) {
        previousClick = -1;
        if ((mode == Mode.ONE || mode == Mode.HOLD) && e.count == 2) {
            clock.cancel(hold);
            mode = Mode.PAIR;
            rightTap = !brakeTap;
            for (int i=0; i<2; i++) {
                ids[i] = e.id[i]; startX[i] = e.x[i]; startY[i] = e.y[i];
            }
            anchor((e.x[0]+e.x[1])/2, (e.y[0]+e.y[1])/2, e.time);
            initialSpan = lastSpan = (float) Math.hypot(e.x[0]-e.x[1], e.y[0]-e.y[1]);
        } else if (e.count == 3 && mode == Mode.PAIR) {
            rightTap = false;
            mode = target.canCycle() ? Mode.THREE : Mode.TAIL;
            cycleIndex = 0;
            for (int i=0; i<3; i++) {
                ids[i] = e.id[i]; startX[i] = e.x[i]; startY[i] = e.y[i];
            }
        } else {
            rightTap = false;
            if (mode == Mode.THREE) cancel();
        }
    }

    private void one(Touches e) {
        int i = find(e, ids[0]);
        if (i < 0) return;
        boolean lifting = (e.action == Touches.UP || e.action == Touches.POINTER_UP) && i == e.index;
        float x = e.x[i], y = e.y[i];
        if (!lifting) velocity.add(e.time,x,y);
        if (mode == Mode.HOLD && Math.hypot(x-anchorX,y-anchorY) > slop) startDrag();
        else if (mode == Mode.ONE && Math.hypot(x-anchorX,y-anchorY) > slop) {
            clock.cancel(hold);
            previousClick = -1;
            int hit = target.fingerTarget();
            boolean across = hit == EDGE_X ? Math.abs(x-anchorX) > Math.abs(y-anchorY)
                    : hit == EDGE_Y && Math.abs(y-anchorY) > Math.abs(x-anchorX);
            // Title buttons cancel. A swipe starting on a settings control can still scroll.
            if (hit == BUTTON) {
                mode = lifting ? Mode.IDLE : Mode.TAIL;
                return;
            }
            if ((across || hit == CORNER || hit == TITLE) && target.fingerPress(true,anchorX,anchorY)) {
                mode = Mode.DRAG;
                decoration=true;
            } else if (target.beginScroll(anchorX,anchorY)) {
                mode = Mode.SCROLL;
                scrolling = true;
            } else startDrag();
        }
        if (mode == Mode.SCROLL) {
            scrollTo(x,y);
        } else if (mode == Mode.DRAG) {
            target.touch(lifting ? Touches.UP : Touches.MOVE, x, y);
        } else if (mode == Mode.HOLD) {
            if (lifting) longPressed();
        } else if (lifting && !brakeTap && (target.fingerTarget()==BUTTON || target.fingerTarget()==CONTROL)) {
            // If the surface changed, don't retarget this tap to whatever replaced it.
            tapped = target.fingerPress(false,x,y);
            previousClick = -1;
        } else if (lifting && !brakeTap) {
            boolean repeat = target.desktopActions() && previousClick >= 0 && firstDown-previousClick <= doubleTapMs &&
                    Math.hypot(x-clickX,y-clickY) <= slop;
            if (!repeat) { clickX = anchorX; clickY = anchorY; }
            tapped = true;
            target.touch(Touches.DOWN,clickX,clickY);
            target.touch(Touches.UP,clickX,clickY);
            previousClick = repeat ? -1 : e.time;
        }
        // While below slop retain the original point so the first scroll frame includes threshold travel.
        if (mode != Mode.ONE) { lastX = x; lastY = y; }
        if (lifting) {
            clock.cancel(hold);
            if (mode == Mode.SCROLL) {
                if (e.count == 1) releaseScroll(e.time);
                else flush();
            }
            mode = e.count == 1 ? Mode.IDLE : Mode.TAIL;
        }
    }

    private void pair(Touches e) {
        int i = find(e, ids[0]), j = find(e, ids[1]);
        if (i < 0 || j < 0) return;
        float x = (e.x[i]+e.x[j])/2, y = (e.y[i]+e.y[j])/2;
        float span = (float) Math.hypot(e.x[i]-e.x[j],e.y[i]-e.y[j]);
        boolean lifting = e.action == Touches.POINTER_UP && (e.index == i || e.index == j);
        if (!lifting) velocity.add(e.time,x,y);
        if (mode == Mode.PAIR) {
            float dx = x-anchorX, dy = y-anchorY;
            float dx0 = e.x[i]-startX[0], dy0 = e.y[i]-startY[0];
            float dx1 = e.x[j]-startX[1], dy1 = e.y[j]-startY[1];
            double travel = Math.hypot(dx,dy), stretch = Math.abs(span-initialSpan);
            if (Math.hypot(dx0,dy0)>slop || Math.hypot(dx1,dy1)>slop) rightTap = false;
            if (stretch > slop && stretch > travel) mode = Mode.PINCH;
            else if (travel > slop && dx0*dx1+dy0*dy1 > 0) {
                if (!target.desktopActions()) mode = Mode.PINCH; // Native fullscreen keeps its viewport transform.
                else if (target.zoom() > 1.001f) mode = Mode.PAN;
                else if (target.beginScroll(anchorX,anchorY)) {
                    scrolling = true;
                    mode = Mode.PAIR_SCROLL;
                } else mode = Mode.PINCH;
            }
        }
        if (mode != Mode.PAIR) {
            rightTap = false;
            if (mode == Mode.PAIR_SCROLL) scrollTo(x,y);
            else if (mode == Mode.PAN || mode == Mode.PINCH) {
                float ratio = mode == Mode.PINCH && lastSpan > 1 && span > 1 ? span/lastSpan : 1;
                target.transform(ratio,lastX,lastY,x,y);
            }
            lastX = x; lastY = y; lastSpan = span;
        }
        if (lifting) {
            int remaining = e.index == i ? j : i;
            tailX = e.x[remaining]; tailY = e.y[remaining];
            if (scrolling) flush();
            mode = Mode.TAIL;
        }
    }

    private void moveThree(Touches e) {
        if (!target.canCycle()) {
            if (cycleOpen) target.finishCycle(true);
            cycleOpen = false;
            mode = Mode.TAIL;
            return;
        }
        float step = 56*density, total=0, min=Float.MAX_VALUE, max=-Float.MAX_VALUE;
        for (int n=0; n<3; n++) {
            int i = find(e,ids[n]);
            if (i<0) return;
            float dx = e.x[i]-startX[n], dy = e.y[i]-startY[n];
            if (Math.abs(dy)>step && Math.abs(dy)>Math.abs(dx)) return;
            total+=dx; min=Math.min(min,dx); max=Math.max(max,dx);
        }
        if (max-min>step) return;
        int next = (int)(-total/(3*step));
        while (next != cycleIndex) {
            int direction = Integer.signum(next-cycleIndex);
            target.cycle(direction);
            cycleOpen = true;
            cycleIndex += direction;
        }
    }
}
