package com.termux.x11;

import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import io.github.n2ray.xdesk.input.Scheduler;
import io.github.n2ray.xdesk.input.Touches;
import io.github.n2ray.xdesk.input.Tuning;

/**
 * Android's side of input-core: MotionEvents into Touches without allocating, a view's handler as the timer. The Mac
 * viewer (ScreenShareActivity) runs the same gesture engine and takes the same copy of the events.
 */
public final class MotionTouches {
    private MotionTouches() { }

    /** Copies the event; pointers beyond Touches.MAX are left out, and their own downs and ups become moves. */
    public static Touches fill(Touches t, MotionEvent e) {
        return fill(t, e, -1);
    }

    public static Touches fill(Touches t, MotionEvent e, int history) {
        int action = history < 0 ? e.getActionMasked() : MotionEvent.ACTION_MOVE;
        int index = e.getActionIndex();
        if ((action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_POINTER_UP) && index >= Touches.MAX) {
            action = MotionEvent.ACTION_MOVE;
            index = 0;
        }
        t.action = action;
        t.index = action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_POINTER_UP ? index : 0;
        t.time = history < 0 ? e.getEventTime() : e.getHistoricalEventTime(history);
        t.tool = e.getToolType(0);
        int n = Math.min(e.getPointerCount(), Touches.MAX);
        t.count = n;
        for (int i = 0; i < n; i++) {
            t.id[i] = e.getPointerId(i);
            t.x[i] = history < 0 ? e.getX(i) : e.getHistoricalX(i, history);
            t.y[i] = history < 0 ? e.getY(i) : e.getHistoricalY(i, history);
        }
        return t;
    }

    /** The system's timings (they follow the accessibility settings) and the screen's density. */
    public static Tuning tuning(View v) {
        Tuning t = new Tuning();
        t.density = v.getResources().getDisplayMetrics().density;
        android.util.DisplayMetrics metrics = v.getResources().getDisplayMetrics();
        t.physicalX = physicalUnitsPerDp(metrics.density, metrics.xdpi);
        t.physicalY = physicalUnitsPerDp(metrics.density, metrics.ydpi);
        t.longPressMs = ViewConfiguration.getLongPressTimeout();
        t.doubleTapMs = ViewConfiguration.getDoubleTapTimeout();
        return t;
    }

    private static float physicalUnitsPerDp(float density, float dpi) {
        // Some OEMs publish zero or an implausible display calibration. Use the Android dp convention then.
        return Float.isFinite(dpi) && dpi >= 72 && dpi <= 1200 ? density * 160f / dpi : 1;
    }

    public static Scheduler scheduler(final View v) {
        return new Scheduler() {
            @Override public void post(Runnable r, long delayMs) { v.postDelayed(r, delayMs); }
            @Override public void cancel(Runnable r) { v.removeCallbacks(r); }
            @Override public long now() { return SystemClock.uptimeMillis(); }
        };
    }
}
