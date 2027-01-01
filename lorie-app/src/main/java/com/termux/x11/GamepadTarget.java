// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction;
import com.termux.x11.app.R;
import java.util.function.Consumer;

/** Calibrate against the content rectangle, independently of the phone's aspect ratio. */
@android.annotation.SuppressLint("ViewConstructor") // Only created during calibration for a specific content rectangle.
final class GamepadTarget extends View {
    private final Paint pen=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF area=new RectF();
    private final float aspect;
    private final boolean stick;
    private final Consumer<GamepadBinding> done;
    private float x, y, radius;
    private boolean down;

    GamepadTarget(Context c,float aspect,boolean stick,Consumer<GamepadBinding> done) {
        super(c);
        this.aspect=aspect;
        this.stick=stick;
        this.done=done;
        setClickable(true);
        setContentDescription(c.getString(stick?R.string.xd_pad_target_stick:R.string.xd_pad_target_point));
        setBackgroundColor(0x55000000);
        pen.setTextSize(Style.dp(c,14));
        pen.setTextAlign(Paint.Align.CENTER);
        pen.setStrokeWidth(Style.dp(c,2));
    }

    @Override protected void onSizeChanged(int w,int h,int oldW,int oldH) {
        float height=Math.min(h,w/aspect), width=height*aspect;
        area.set((w-width)/2,(h-height)/2,(w+width)/2,(h+height)/2);
        x=area.centerX();
        y=area.centerY();
        radius=stick ? height*.1f : 0;
        down=false;
    }

    @Override public boolean performClick() {
        if (area.isEmpty() || !area.contains(x,y)) return false;
        super.performClick();
        done.accept(new GamepadBinding((x-area.left)/area.width(),(y-area.top)/area.height(),
                stick ? Math.max(.02f,radius/area.height()) : 0f,aspect));
        return true;
    }

    @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo node) {
        super.onInitializeAccessibilityNodeInfo(node);
        node.setScrollable(true);
        node.setDismissable(true);
        node.addAction(AccessibilityAction.ACTION_DISMISS);
        node.addAction(AccessibilityAction.ACTION_SCROLL_UP);
        node.addAction(AccessibilityAction.ACTION_SCROLL_DOWN);
        node.addAction(AccessibilityAction.ACTION_SCROLL_LEFT);
        node.addAction(AccessibilityAction.ACTION_SCROLL_RIGHT);
        if (stick) {
            node.addAction(AccessibilityAction.ACTION_SCROLL_FORWARD);
            node.addAction(AccessibilityAction.ACTION_SCROLL_BACKWARD);
        }
        if (!area.isEmpty()) node.setStateDescription("X "+Math.round(100*(x-area.left)/area.width())+
                "%  Y "+Math.round(100*(y-area.top)/area.height())+"%"+
                (stick ? "  R "+Math.round(100*radius/area.height())+"%" : ""));
    }

    @Override public boolean performAccessibilityAction(int action,android.os.Bundle args) {
        if (action==AccessibilityNodeInfo.ACTION_DISMISS) { done.accept(null); return true; }
        if (action==android.R.id.accessibilityActionScrollLeft) x-=area.width()*.025f;
        else if (action==android.R.id.accessibilityActionScrollRight) x+=area.width()*.025f;
        else if (action==android.R.id.accessibilityActionScrollUp) y-=area.height()*.025f;
        else if (action==android.R.id.accessibilityActionScrollDown) y+=area.height()*.025f;
        else if (stick && action==AccessibilityNodeInfo.ACTION_SCROLL_FORWARD) radius+=area.height()*.02f;
        else if (stick && action==AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD) radius-=area.height()*.02f;
        else return super.performAccessibilityAction(action,args);
        x=GamepadLayout.clamp(x,area.left,area.right-1);
        y=GamepadLayout.clamp(y,area.top,area.bottom-1);
        radius=GamepadLayout.clamp(radius,area.height()*.02f,area.height()*.5f);
        down=true;
        invalidate();
        sendAccessibilityEvent(android.view.accessibility.AccessibilityEvent.TYPE_VIEW_SCROLLED);
        return true;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        switch(e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                down=area.contains(e.getX(),e.getY());
                x=e.getX(); y=e.getY(); radius=0;
                break;
            case MotionEvent.ACTION_MOVE:
            case MotionEvent.ACTION_UP:
                if (!down) return true;
                if (stick) radius=Math.min(area.height()/2,(float)Math.hypot(e.getX()-x,e.getY()-y));
                if (e.getActionMasked()==MotionEvent.ACTION_UP) {
                    down=false;
                    performClick();
                }
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                down=false;
                done.accept(null);
                break;
            case MotionEvent.ACTION_CANCEL:
                down=false;
                break;
        }
        invalidate();
        return true;
    }

    @Override protected void onDraw(Canvas canvas) {
        pen.setStyle(Paint.Style.STROKE);
        pen.setColor(Color.WHITE);
        canvas.drawRect(area,pen);
        pen.setColor(0x55ffffff);
        for (int n=1;n<10;n++) {
            float u=area.left+area.width()*n/10, v=area.top+area.height()*n/10;
            canvas.drawLine(area.left,v,area.right,v,pen);
            canvas.drawLine(u,area.top,u,area.bottom,pen);
        }
        if (down) {
            pen.setColor(Color.WHITE);
            canvas.drawCircle(x,y,Math.max(Style.dp(getContext(),6),radius),pen);
        }
        pen.setStyle(Paint.Style.FILL);
        pen.setColor(Color.WHITE);
        pen.setShadowLayer(5,0,1,Color.BLACK);
        String hint=getContentDescription().toString();
        float textSize=pen.getTextSize();
        if (pen.measureText(hint)>getWidth()*.94f) pen.setTextSize(textSize*getWidth()*.94f/pen.measureText(hint));
        canvas.drawText(hint,getWidth()/2f,textSize*2,pen);
        pen.setTextSize(textSize);
        pen.clearShadowLayer();
    }
}
