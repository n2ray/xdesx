// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.ViewConfiguration;
import io.github.n2ray.xdesx.input.GestureOutput;
import io.github.n2ray.xdesx.input.Scheduler;
import io.github.n2ray.xdesx.input.Touches;
import io.github.n2ray.xdesx.input.Touchpad;
import io.github.n2ray.xdesx.input.Tuning;
import io.github.n2ray.xdesx.input.ViewportGestures;

/**
 * Fingers on a browser's page, through the phone's own two gesture engines: on the picture itself, as on the phone's
 * desktop, or as a touchpad. The page only says where the fingers are. Main thread.
 */
final class WebTouch implements Scheduler {
    private final Handler clock = new Handler(Looper.getMainLooper());
    private final Touches touches = new Touches();
    private final Tuning tuning = new Tuning();
    private final Touchpad pad;
    private final ViewportGestures.Target desktop;
    private ViewportGestures picture;
    private float pictureScale;
    private boolean onPicture = true;

    WebTouch(GestureOutput output, PhoneDesktopViewport.Touch touch, PhoneDesktopViewport.Scroll scroll,
             PhoneDesktopViewport.DesktopActions actions) {
        tuning.desktopPad = true;
        tuning.longPressMs = Math.max(600, ViewConfiguration.getLongPressTimeout());
        tuning.doubleTapMs = ViewConfiguration.getDoubleTapTimeout();
        pad = new Touchpad(tuning, this, output);
        desktop = new ViewportGestures.Target() {
            public float zoom() { return 1; }
            public void transform(float ratio, float fromX, float fromY, float toX, float toY) { }
            public void touch(int action, float x, float y) { touch.send(action, x, y); }
            public boolean beginScroll(float x, float y) { return scroll.begin(x, y); }
            public void scroll(float dx, float dy) { scroll.move(dx, dy); }
            public void endScroll() { scroll.end(); }
            public boolean desktopActions() { return actions.available(); }
            public boolean canCycle() { return actions.canCycle(); }
            public void context(float x, float y) { actions.contextClick(x, y); }
            public void cycle(int step) { actions.cycle(step); }
            public void finishCycle(boolean cancel) { actions.finishCycle(cancel); }
        };
    }

    boolean onPicture() { return onPicture; }

    void onPicture(boolean on) {
        if (on == onPicture) return;
        cancel();
        onPicture = on;
    }

    void cancel() {
        if (picture != null) picture.cancel();
        pad.cancel();
    }

    /**
     * @param action MotionEvent's, with its pointer index
     * @param x      in pixels of the desktop, scale of them per CSS pixel of the page
     * @param like   the phone's touchpad, whose settings count here too
     */
    // ponytail: timed by arrival, so a network that stalls distorts a fling; send the page's own times if that shows
    void touch(int action, int[] ids, float[] x, float[] y, float scale, Tuning like) {
        touches.set(action & MotionEvent.ACTION_MASK, action >> MotionEvent.ACTION_POINTER_INDEX_SHIFT, now());
        for (int i = 0; i < ids.length; i++) touches.pointer(ids[i], x[i], y[i]);
        if (touches.action == Touches.DOWN && (picture == null || pictureScale != scale)) {
            if (picture != null) picture.cancel();
            pictureScale = scale;
            picture = new ViewportGestures(this, desktop, scale, Tuning.SLOP_DP * scale,
                    ViewConfiguration.getLongPressTimeout(), tuning.doubleTapMs);
        }
        if (onPicture) {
            if (picture != null) picture.onTouch(touches);
            return;
        }
        if (touches.action == Touches.DOWN) {
            tuning.density = scale;
            tuning.pointerSpeed = like.pointerSpeed;
            tuning.scrollStepDp = like.scrollStepDp;
            tuning.naturalScroll = like.naturalScroll;
            tuning.macTracking = like.macTracking;
        }
        tuning.rightDrag = like.rightDrag;
        tuning.systemPointerAcceleration = like.systemPointerAcceleration;
        pad.onTouch(touches);
    }

    @Override public void post(Runnable r, long delayMs) { clock.postDelayed(r, delayMs); }
    @Override public void cancel(Runnable r) { clock.removeCallbacks(r); }
    @Override public long now() { return SystemClock.uptimeMillis(); }
}
