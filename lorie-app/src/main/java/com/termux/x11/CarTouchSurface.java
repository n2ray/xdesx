// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.view.MotionEvent;
import android.view.SurfaceView;
import android.view.ViewConfiguration;

/** Raw car display touches. A completed single tap also sends the local accessibility event. */
final class CarTouchSurface extends SurfaceView {
    interface Target { boolean send(CarTouchSurface view, MotionEvent event); }
    private Target target;
    private final int slop;
    private float downX, downY;
    private boolean candidate;

    public CarTouchSurface(Context context) {
        super(context);
        slop = ViewConfiguration.get(context).getScaledTouchSlop();
        setSoundEffectsEnabled(false);
    }

    void routeTo(Target target) {
        this.target = target;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (target == null || !target.send(this, e)) return false;
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            candidate = true;
            downX = e.getX();
            downY = e.getY();
        } else if (candidate) {
            float dx = e.getX() - downX, dy = e.getY() - downY;
            if (action == MotionEvent.ACTION_CANCEL || e.getPointerCount() != 1 ||
                    dx * dx + dy * dy > slop * slop ||
                    e.getEventTime() - e.getDownTime() >= ViewConfiguration.getLongPressTimeout()) {
                candidate = false;
            } else if (action == MotionEvent.ACTION_UP) {
                candidate = false;
                performClick();
            }
        }
        return true;
    }

    @Override public boolean performClick() {
        // Only a real touch has coordinates. Never fabricate a tap on an arbitrary car control.
        return super.performClick();
    }
}
