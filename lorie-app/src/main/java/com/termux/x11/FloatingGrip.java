// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.SharedPreferences;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

/** Drag within the controller, remember a relative position and double tap to reset. */
@android.annotation.SuppressLint("ViewConstructor") // A handle belongs to a specific floating row.
final class FloatingGrip extends androidx.appcompat.widget.AppCompatTextView {
    private final View bar;
    private final SharedPreferences preferences;
    private final String keyX,keyY;
    private final int slop;
    private int left,top,travelX,travelY,defaultY;
    private float defaultX,fractionX,fractionY,startX,startY,initialX,initialY,tapX,tapY;
    private boolean moved;
    private long previousTap;

    FloatingGrip(View bar, String key) {
        super(bar.getContext());
        this.bar=bar;
        preferences=getContext().getSharedPreferences("xdesx-phone",0);
        keyX=key+"-position-x";
        keyY=key+"-position-y";
        slop=ViewConfiguration.get(getContext()).getScaledTouchSlop();
        setText("⠿");
        setGravity(Gravity.CENTER);
        setSoundEffectsEnabled(false);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
        loadPosition();
    }

    void bounds(int x,int y,int dx,int dy,float resetX,int resetY) {
        left=x;
        top=y;
        travelX=Math.max(0,dx);
        travelY=Math.max(0,dy);
        defaultX=resetX;
        defaultY=Math.max(top,Math.min(resetY,top+travelY));
        place();
    }

    private void place() {
        bar.setX(left+(Float.isNaN(fractionX) ? defaultX : fractionX)*travelX);
        bar.setY(Float.isNaN(fractionY) ? defaultY : top+fractionY*travelY);
    }

    private void savePosition() {
        preferences.edit().putFloat(keyX,fractionX).putFloat(keyY,fractionY).apply();
    }

    private void loadPosition() {
        fractionX=preferences.getFloat(keyX,Float.NaN);
        fractionY=preferences.getFloat(keyY,Float.NaN);
    }

    private static float unit(float n) { return Math.max(0f,Math.min(1f,n)); }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (!isShown()) return false;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                startX=e.getRawX(); startY=e.getRawY();
                initialX=bar.getX(); initialY=bar.getY();
                moved=false;
                break;
            case MotionEvent.ACTION_MOVE:
                float dx=e.getRawX()-startX, dy=e.getRawY()-startY;
                if (!moved && dx*dx + dy*dy <= slop*slop) break;
                if (travelX>0) fractionX=unit((initialX+dx-left)/travelX);
                if (travelY>0) fractionY=unit((initialY+dy-top)/travelY);
                moved=true;
                place();
                break;
            case MotionEvent.ACTION_UP:
                if (moved) {
                    previousTap=0;
                    savePosition();
                } else {
                    long now=e.getEventTime();
                    int radius=ViewConfiguration.get(getContext()).getScaledDoubleTapSlop();
                    float tx=startX-tapX, ty=startY-tapY;
                    if (previousTap!=0 && now-previousTap<=ViewConfiguration.getDoubleTapTimeout()
                            && tx*tx+ty*ty<=radius*radius) {
                        previousTap=0;
                        performClick();
                    } else {
                        previousTap=now;
                        tapX=startX; tapY=startY;
                    }
                }
                break;
            case MotionEvent.ACTION_CANCEL:
                previousTap=0;
                loadPosition();
                place();
                break;
        }
        return true;
    }

    @Override public boolean performClick() {
        if (!isShown()) return false;
        super.performClick();
        fractionX=Float.NaN;
        fractionY=Float.NaN;
        preferences.edit().remove(keyX).remove(keyY).apply();
        place();
        return true;
    }

    @Override public void onInitializeAccessibilityNodeInfo(android.view.accessibility.AccessibilityNodeInfo node) {
        super.onInitializeAccessibilityNodeInfo(node);
        node.setScrollable(true);
        node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_UP);
        node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_DOWN);
        node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_LEFT);
        node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_RIGHT);
    }

    @Override public boolean performAccessibilityAction(int action, android.os.Bundle args) {
        if (isShown()) {
            if (action == android.R.id.accessibilityActionScrollLeft ||
                    action == android.R.id.accessibilityActionScrollRight) {
                fractionX=unit((bar.getX()-left)/Math.max(1,travelX) +
                        (action == android.R.id.accessibilityActionScrollLeft ? -.1f : .1f));
            } else if (action == android.R.id.accessibilityActionScrollUp ||
                    action == android.R.id.accessibilityActionScrollDown) {
                int travel=Math.max(1,travelY);
                fractionY=unit((bar.getY()-top)/travel +
                        (action == android.R.id.accessibilityActionScrollUp ? -.1f : .1f));
            } else return super.performAccessibilityAction(action,args);
            place();
            savePosition();
            return true;
        }
        return super.performAccessibilityAction(action,args);
    }
}
