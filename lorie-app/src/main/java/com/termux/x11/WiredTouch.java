// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.view.MotionEvent;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import io.github.n2ray.xdesx.input.Touches;

/** Created only when a touchscreen sends a finger to the external desktop. */
final class WiredTouch {
    final LorieView view;
    final float density;
    private final Touches sample=new Touches();
    private final DesktopGestures gestures;
    private final TouchTip tip;
    private final ViewGroup parent;

    WiredTouch(LorieView screen,PhoneDesktopViewport.Touch touch,PhoneDesktopViewport.Scroll scroll,
               PhoneDesktopViewport.DesktopActions actions) {
        view=screen;
        parent=(ViewGroup)view.getParent();
        density=view.getResources().getDisplayMetrics().density;
        tip=new TouchTip(view.getContext());
        tip.attach(view);
        tip.layout(0,0,tip.size,tip.size);
        parent.getOverlay().add(tip);
        gestures=new DesktopGestures(MotionTouches.scheduler(view),touch,scroll,actions,density,
                ViewConfiguration.get(view.getContext()).getScaledTouchSlop()) {
            // MainActivity installs the listener on the parent. Convert to renderer-local pixels once.
            @Override float localX(float x) { return x-view.getX(); }
            @Override float localY(float y) { return y-view.getY(); }
            @Override void point(float x,float y) { tip.place(x,y,view.getX(),view.getY(),1); }
            @Override void hide() { tip.hideTip(); }
        };
    }

    void dispatch(MotionEvent event) {
        if (event.getActionMasked()==MotionEvent.ACTION_MOVE && !gestures.draggingDecoration())
            for (int i=0;i<event.getHistorySize();i++)
                gestures.onTouch(MotionTouches.fill(sample,event,i),true);
        gestures.onTouch(MotionTouches.fill(sample,event),true);
    }

    void close() {
        gestures.cancel();
        tip.detach();
        parent.getOverlay().remove(tip);
    }
}
