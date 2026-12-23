// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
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
    private ViewportGestures gestures;
    private DesktopActions actions;
    private final Paint ink=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final float density=getResources().getDisplayMetrics().density;
    private boolean finger, dot;
    private final android.view.View tip;
    private TouchpadView touchpad;
    private float zoom=1, left, top;

    public PhoneDesktopViewport(Context context) {
        super(context);
        setSoundEffectsEnabled(false);
        screen=new SurfaceView(context);
        screen.setPivotX(0);
        screen.setPivotY(0);
        addView(screen,new LayoutParams(-1,-1));
        // A tiny display list translated above SurfaceView, never a desktop-size redraw.
        tip=new android.view.View(context) {
            @Override protected void onDraw(Canvas canvas) {
                float cx=getWidth()/2f,cy=getHeight()/2f;
                ink.setColor(0xe6ffffff);
                canvas.drawCircle(cx,cy,6*density,ink);
                ink.setColor(0xd9006aff);
                canvas.drawCircle(cx,cy,4.5f*density,ink);
            }
        };
        tip.setVisibility(INVISIBLE);
        tip.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        int size=(int)Math.ceil(12*density);
        addView(tip,new LayoutParams(size,size));
    }

    void routeToPad(TouchpadView touchpad) {
        this.touchpad=touchpad;
    }

    void bind(Touch touch, Scroll scroll, DesktopActions desktop) {
        Context context=getContext();
        actions=desktop;
        gestures = new ViewportGestures(MotionTouches.scheduler(this), new ViewportGestures.Target() {
            public float zoom() { return zoom; }
            public void transform(float ratio,float fromX,float fromY,float toX,float toY) {
                float next = Math.max(1, Math.min(2.5f, zoom*ratio));
                setTransform(next,toX-(fromX-left)*next/zoom,toY-(fromY-top)*next/zoom);
            }
            public void touch(int action,float x,float y) { touch.send(action,(x-left)/zoom,(y-top)/zoom); }
            public int fingerTarget() { return dot ? desktop.fingerTarget() : 0; }
            public boolean fingerPress(boolean drag,float x,float y) {
                return dot && desktop.fingerPress(drag,(x-left)/zoom,(y-top)/zoom);
            }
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

    void cancelGestures() {
        if (gestures!=null) gestures.cancel();
        endFinger();
    }

    private void endFinger() {
        if (finger) actions.fingerEnd();
        finger=false;
        if (dot) { dot=false; tip.setVisibility(INVISIBLE); }
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (!focused && finger) cancelGestures();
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
        if (action==MotionEvent.ACTION_DOWN) {
            if (finger) cancelGestures();
            finger=event.getToolType(0)==MotionEvent.TOOL_TYPE_FINGER &&
                    event.isFromSource(android.view.InputDevice.SOURCE_TOUCHSCREEN) &&
                    actions.fingerDown((event.getX()-left)/zoom,(event.getY()-top)/zoom,density/zoom);
            dot=finger;
        } else if (action==MotionEvent.ACTION_POINTER_DOWN && dot) {
            if (gestures.draggingDecoration()) gestures.cancel();
            dot=false;
            tip.setVisibility(INVISIBLE);
        }
        if (dot && (action==MotionEvent.ACTION_MOVE || action==MotionEvent.ACTION_DOWN)) {
            tip.setX(event.getX()-tip.getWidth()/2f);
            tip.setY(event.getY()-tip.getHeight()/2f);
            if (action==MotionEvent.ACTION_DOWN) tip.setVisibility(VISIBLE);
        }
        if (action == MotionEvent.ACTION_MOVE && !gestures.draggingDecoration())
            for (int i=0; i<event.getHistorySize(); i++)
                gestures.onTouch(MotionTouches.fill(sample,event,i));
        gestures.onTouch(MotionTouches.fill(sample,event));
        if (action==MotionEvent.ACTION_UP || action==MotionEvent.ACTION_CANCEL) endFinger();
        if (gestures.tapped()) performClick();
        if (event.getActionMasked()==MotionEvent.ACTION_UP && zoom<1.02f && zoom!=1) setTransform(1,0,0);
        return true;
    }
}
