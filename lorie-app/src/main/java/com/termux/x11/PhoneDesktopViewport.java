// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.view.MotionEvent;
import android.view.SurfaceView;
import android.view.ViewConfiguration;
import android.widget.FrameLayout;

import io.github.n2ray.xdesx.input.Touches;

/** Magnify the local view of the desktop without resizing its virtual display. */
final class PhoneDesktopViewport extends FrameLayout {
    interface Touch { void send(int action, float x, float y); }
    interface Scroll {
        boolean begin(float x,float y);
        void move(float dx,float dy);
        default void end() { }
    }
    interface DesktopActions {
        boolean available();
        boolean fingerDown(float x,float y,float pixelsPerDp);
        int fingerTarget();
        boolean fingerPress(boolean drag,float x,float y);
        void fingerEnd();
        default boolean canCycle() { return available(); }
        void contextClick(float x,float y);
        void cycle(int direction);
        void finishCycle(boolean cancel);
    }

    final SurfaceView screen;
    private final Touches sample = new Touches();
    private DesktopGestures gestures;
    private final float density=getResources().getDisplayMetrics().density;
    private final TouchTip tip;
    private TouchpadView touchpad;
    private float zoom=1, left, top;

    public PhoneDesktopViewport(Context context) {
        super(context);
        setSoundEffectsEnabled(false);
        screen=new SurfaceView(context);
        screen.setPivotX(0);
        screen.setPivotY(0);
        addView(screen,new LayoutParams(-1,-1));
        tip=new TouchTip(context);
        tip.attach(screen);
        addView(tip,new LayoutParams(tip.size,tip.size));
    }

    void routeToPad(TouchpadView touchpad) {
        this.touchpad=touchpad;
    }

    void bind(Touch touch, Scroll scroll, DesktopActions desktop) {
        unbind();
        gestures = new DesktopGestures(MotionTouches.scheduler(this),touch,scroll,desktop,
                density,ViewConfiguration.get(getContext()).getScaledTouchSlop()) {
            @Override public float zoom() { return PhoneDesktopViewport.this.zoom; }
            @Override public void transform(float ratio,float fromX,float fromY,float toX,float toY) {
                float next=Math.max(1,Math.min(2.5f,zoom*ratio));
                setTransform(next,toX-(fromX-left)*next/zoom,toY-(fromY-top)*next/zoom);
            }
            @Override float localX(float x) { return (x-left)/zoom; }
            @Override float localY(float y) { return (y-top)/zoom; }
            @Override void point(float x,float y) { tip.place(x,y,left,top,zoom); }
            @Override void hide() { tip.hideTip(); }
        };
    }

    boolean bound() { return gestures!=null; }

    void unbind() {
        cancelGestures();
        gestures=null;
    }

    @Override protected void onLayout(boolean changed,int l,int t,int r,int b) {
        // A 180-degree turn can move the control rail to the opposite edge without changing viewport size.
        if (changed && laidOut && (l!=layoutLeft || t!=layoutTop)) cancelGestures();
        layoutLeft=l;
        layoutTop=t;
        laidOut=true;
        super.onLayout(changed,l,t,r,b);
    }
    private int layoutLeft,layoutTop;
    private boolean laidOut;

    @Override public boolean onInterceptTouchEvent(MotionEvent event) { return true; }

    @Override protected void onSizeChanged(int w,int h,int oldW,int oldH) {
        super.onSizeChanged(w,h,oldW,oldH);
        reset();
    }

    void reset() {
        cancelGestures();
        setTransform(1,0,0);
    }

    void cancelGestures() {
        if (gestures!=null) gestures.cancel();
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (!focused && gestures!=null && gestures.touching()) cancelGestures();
    }

    private void setTransform(float scale,float x,float y) {
        zoom=scale;
        left=Math.max(getWidth()*(1-scale),Math.min(0,x));
        top=Math.max(getHeight()*(1-scale),Math.min(0,y));
        screen.setScaleX(scale);
        screen.setScaleY(scale);
        screen.setTranslationX(left);
        screen.setTranslationY(top);
    }

    @Override protected void onDetachedFromWindow() {
        reset();
        super.onDetachedFromWindow();
    }

    @Override public boolean performClick() {
        // The desktop already received the gesture. Notify local accessibility services only.
        return super.performClick();
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        if (touchpad!=null && event.isFromSource(android.view.InputDevice.SOURCE_TOUCHSCREEN)
                && touchpad.onTouchEvent(event)) return true;
        if (gestures==null) return super.onTouchEvent(event);
        int action=event.getActionMasked();
        if (action == MotionEvent.ACTION_MOVE && !gestures.draggingDecoration())
            for (int i=0; i<event.getHistorySize(); i++)
                gestures.onTouch(MotionTouches.fill(sample,event,i),true);
        gestures.onTouch(MotionTouches.fill(sample,event),
                event.isFromSource(android.view.InputDevice.SOURCE_TOUCHSCREEN));
        if (gestures.tapped()) performClick();
        if (event.getActionMasked()==MotionEvent.ACTION_UP && zoom<1.02f && zoom!=1) setTransform(1,0,0);
        return true;
    }
}
