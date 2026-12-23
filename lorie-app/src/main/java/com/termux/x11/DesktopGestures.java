// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.view.ViewConfiguration;
import io.github.n2ray.xdesx.input.Scheduler;
import io.github.n2ray.xdesx.input.Touches;
import io.github.n2ray.xdesx.input.ViewportGestures;

/** One gesture lifecycle for direct desktop input. Only the local viewport can magnify its surface. */
class DesktopGestures implements ViewportGestures.Target {
    private final PhoneDesktopViewport.Touch output;
    private final PhoneDesktopViewport.Scroll wheel;
    private final PhoneDesktopViewport.DesktopActions actions;
    private final ViewportGestures engine;
    private final float density;
    private boolean finger, single;

    DesktopGestures(Scheduler scheduler, PhoneDesktopViewport.Touch touch, PhoneDesktopViewport.Scroll scroll,
                    PhoneDesktopViewport.DesktopActions actions, float density, float slop) {
        this.output=touch;
        this.wheel=scroll;
        this.actions=actions;
        this.density=density;
        engine=new ViewportGestures(scheduler,this,density,slop,
                ViewConfiguration.getLongPressTimeout(),ViewConfiguration.getDoubleTapTimeout());
    }

    public float zoom() { return 1; }
    public void transform(float ratio,float fromX,float fromY,float toX,float toY) { }
    float localX(float x) { return x; }
    float localY(float y) { return y; }
    void point(float x,float y) { }
    void hide() { }

    public void touch(int action,float x,float y) { output.send(action,localX(x),localY(y)); }
    public int fingerTarget() { return single ? actions.fingerTarget() : 0; }
    public boolean fingerPress(boolean drag,float x,float y) {
        return single && actions.fingerPress(drag,localX(x),localY(y));
    }
    public boolean beginScroll(float x,float y) { return wheel.begin(localX(x),localY(y)); }
    public void scroll(float dx,float dy) { wheel.move(dx/zoom(),dy/zoom()); }
    public void endScroll() { wheel.end(); }
    public boolean desktopActions() { return actions.available(); }
    public boolean canCycle() { return actions.canCycle(); }
    public void context(float x,float y) { actions.contextClick(localX(x),localY(y)); }
    public void cycle(int step) { actions.cycle(step); }
    public void finishCycle(boolean cancel) { actions.finishCycle(cancel); }

    boolean tapped() { return engine.tapped(); }
    boolean touching() { return finger; }
    boolean draggingDecoration() { return engine.draggingDecoration(); }
    void cancel() {
        engine.cancel();
        endFinger();
    }
    private void endFinger() {
        if (finger) actions.fingerEnd();
        if (single) hide();
        finger=single=false;
    }

    void onTouch(Touches sample,boolean touchscreen) {
        if (sample.count==0 || sample.action==Touches.CANCEL) {
            engine.onTouch(sample);
            endFinger();
            return;
        }
        if (sample.action==Touches.DOWN) {
            if (finger) cancel();
            finger=single=touchscreen && sample.tool==Touches.TOOL_FINGER &&
                    actions.fingerDown(localX(sample.x[0]),localY(sample.y[0]),density/zoom());
        } else if (sample.action==Touches.POINTER_DOWN && single) {
            if (engine.draggingDecoration()) engine.cancel();
            single=false;
            hide();
        }
        if (single && (sample.action==Touches.DOWN || sample.action==Touches.MOVE))
            point(sample.x[0],sample.y[0]);
        engine.onTouch(sample);
        if (sample.action==Touches.UP) endFinger();
    }
}
