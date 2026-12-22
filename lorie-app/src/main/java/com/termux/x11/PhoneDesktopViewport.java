// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.view.MotionEvent;
import android.view.SurfaceView;
import android.view.ViewConfiguration;
import android.widget.FrameLayout;

import io.github.n2ray.xdesx.input.Touches;
import io.github.n2ray.xdesx.input.ViewportGestures;

/** Magnify the phone's view of the desktop without resizing its virtual display. */
final class PhoneDesktopViewport extends FrameLayout {
    interface Touch { void send(int action, float x, float y); }
    interface Scroll {
        boolean begin(float x,float y);
        void move(float dx,float dy);
        default void end() { }
    }
    interface DesktopActions {
        boolean available();
        default boolean canCycle() { return available(); }
        void contextClick(float x,float y);
        void cycle(int direction);
        void finishCycle(boolean cancel);
    }

    final SurfaceView screen;
    private final Touches sample = new Touches();
    private ViewportGestures gestures;
    private TouchpadView touchpad;
    private float zoom=1, left, top;

    public PhoneDesktopViewport(Context context) {
        super(context);
        setSoundEffectsEnabled(false);
        screen=new SurfaceView(context);
        screen.setPivotX(0);
        screen.setPivotY(0);
        addView(screen,new LayoutParams(-1,-1));
    }

    void routeToPad(TouchpadView touchpad) {
        this.touchpad=touchpad;
    }

    void bind(Touch touch, Scroll scroll, DesktopActions desktop) {
        Context context=getContext();
        gestures = new ViewportGestures(MotionTouches.scheduler(this), new ViewportGestures.Target() {
            public float zoom() { return zoom; }
            public void transform(float ratio,float fromX,float fromY,float toX,float toY) {
                float next = Math.max(1, Math.min(2.5f, zoom*ratio));
                setTransform(next,toX-(fromX-left)*next/zoom,toY-(fromY-top)*next/zoom);
            }
            public void touch(int action,float x,float y) { touch.send(action,(x-left)/zoom,(y-top)/zoom); }
            public boolean beginScroll(float x,float y) { return scroll.begin((x-left)/zoom,(y-top)/zoom); }
            public void scroll(float dx,float dy) { scroll.move(dx/zoom,dy/zoom); }
            public void endScroll() { scroll.end(); }
            public boolean desktopActions() { return desktop.available(); }
            public boolean canCycle() { return desktop.canCycle(); }
            public void context(float x,float y) { desktop.contextClick((x-left)/zoom,(y-top)/zoom); }
            public void cycle(int step) { desktop.cycle(step); }
            public void finishCycle(boolean cancel) { desktop.finishCycle(cancel); }
        },getResources().getDisplayMetrics().density,ViewConfiguration.get(context).getScaledTouchSlop(),
                ViewConfiguration.getLongPressTimeout(),ViewConfiguration.getDoubleTapTimeout());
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

    /** Where the desktop's picture is, in this viewport's coordinates: the surface fills it, panned and zoomed. */
    android.graphics.Rect picture() {
        return new android.graphics.Rect(Math.round(left),Math.round(top),
                Math.round(left+getWidth()*zoom),Math.round(top+getHeight()*zoom));
    }

    void cancelGestures() { if (gestures!=null) gestures.cancel(); }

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
        if (event.getActionMasked() == MotionEvent.ACTION_MOVE)
            for (int i=0; i<event.getHistorySize(); i++)
                gestures.onTouch(MotionTouches.fill(sample,event,i));
        gestures.onTouch(MotionTouches.fill(sample,event));
        if (gestures.tapped()) performClick();
        if (event.getActionMasked()==MotionEvent.ACTION_UP && zoom<1.02f && zoom!=1) setTransform(1,0,0);
        return true;
    }
}
