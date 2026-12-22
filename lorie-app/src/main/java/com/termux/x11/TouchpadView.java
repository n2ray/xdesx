package com.termux.x11;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import com.termux.x11.app.R;
import io.github.n2ray.xdesx.input.GestureOutput;
import io.github.n2ray.xdesx.input.Input;
import io.github.n2ray.xdesx.input.Touches;
import io.github.n2ray.xdesx.input.Touchpad;
import io.github.n2ray.xdesx.input.Tuning;

/** 触摸板（INPUT.md §3.1）。手势都在 input-core 的 Touchpad 里，这里只是界面、震动和把 MotionEvent 交过去。 */
final class TouchpadView extends View {
    static final float TAP_SLOP_DP = Tuning.SLOP_DP;
    static final float BASE_GAIN = Tuning.BASE_GAIN;
    static final float ACCEL_PER_DP = Tuning.ACCEL_PER_DP;
    static final float MAX_GAIN = Tuning.MAX_GAIN;

    private final Paint hint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final String[] hints;
    private String screenLabel="";

    void setDesktopScreen(String next){
        if(screenLabel.equals(next))return;
        screenLabel=next;
        if(!used)invalidate();
    }
    private final float density;
    private final Tuning tuning;
    private Touchpad pad;
    private java.util.function.BooleanSupplier systemPointerRoute;
    private java.util.function.IntPredicate rightDrag;
    private final Touches touches = new Touches();
    private boolean used, desktopStyled, desktopDark;
    private long lastSampleAt = Long.MIN_VALUE;

    private GestureOutput output;
    private boolean primaryTap;

    public TouchpadView(Context c) {
        super(c);
        density = c.getResources().getDisplayMetrics().density;
        tuning = MotionTouches.tuning(this);
        setSoundEffectsEnabled(false);
        setBackground(new PadBackground(c, 16));
        hint.setColor(Style.TEXT_DIM);
        hint.setTextSize(15 * density);
        hint.setTextAlign(Paint.Align.CENTER);
        hints = new String[]{c.getString(R.string.xd_pad_hint_move), c.getString(R.string.xd_pad_hint_two), c.getString(R.string.xd_pad_hint_drag)};
    }

    void bind(GestureOutput output, java.util.function.BooleanSupplier systemPointerRoute,
              java.util.function.IntPredicate rightDrag) {
        if (pad != null) throw new IllegalStateException("Already bound");
        this.output = output;
        setClickable(true);
        this.systemPointerRoute = systemPointerRoute;
        this.rightDrag = rightDrag;
        tuning.desktopPad = systemPointerRoute != null;
        if (tuning.desktopPad) tuning.longPressMs = Math.max(600, tuning.longPressMs);
        // Vibrations are the view's, the rest goes on as it is
        pad = new Touchpad(tuning, MotionTouches.scheduler(this), new GestureOutput() {
            @Override public void move(int dx, int dy) { output.move(dx, dy); }
            @Override public void button(int b, boolean down) { output.button(b, down); }
            @Override public void click(int b) {
                if (b == Input.LEFT) primaryTap = true;
                else output.click(b);
            }
            @Override public void scroll(int phase, float dx, float dy) { output.scroll(phase, dx, dy); }
            @Override public void action(int a, int arg) { output.action(a, arg); }
            @Override public void feedback(int kind) { haptic(TouchpadView.this, kind); }
        });
    }

    @Override public boolean performClick() {
        if (output == null) return super.performClick();
        super.performClick();
        output.click(Input.LEFT);
        return true;
    }

    /** Its settings, also for fingers on a browser's page (WebTouch). */
    Tuning tuning() { return tuning; }

    void desktopAppearance(boolean dark) {
        if(desktopStyled && desktopDark==dark)return;
        desktopStyled=true;
        desktopDark=dark;
        setBackground(new DesktopPadSurface(density,dark));
        hint.setColor(ClassicTheme.padHint(dark));
        invalidate();
    }

    /** INPUT.md §13: a light tick for clicks, the long press as before, a firmer one for three- and four-finger gestures. */
    static void haptic(View v, int kind) {
        int h = kind == Input.FEEDBACK_LONG_PRESS ? HapticFeedbackConstants.LONG_PRESS
            : kind == Input.FEEDBACK_GESTURE ? HapticFeedbackConstants.CONFIRM : HapticFeedbackConstants.CLOCK_TICK;
        v.performHapticFeedback(h);
    }

    @Override protected void onDraw(Canvas c) {
        if (used) return;
        float x = getWidth() / 2f, y = getHeight() / 2f;
        if(!screenLabel.isEmpty() && getHeight()>160*density){
            hint.setTextSize(15*density);
            if(hint.measureText(screenLabel)<getWidth()*.92f)
                c.drawText(screenLabel,x,y-58*density,hint);
        }
        Style.fitText(hint, 15 * density, getWidth() * 0.92f, hints);
        c.drawText(hints[0], x, y - 26 * density, hint);
        c.drawText(hints[1], x, y, hint);
        c.drawText(hints[2], x, y + 26 * density, hint);
    }

    /** 双指滚动的速度：1 是默认。手指走的距离不变，每一格变短。 */
    void setScrollSpeed(float s) {
        tuning.setScrollSpeed(s);
    }

    /** 1 = 默认灵敏度。 */
    void setSpeed(float s) {
        tuning.pointerSpeed = s;
    }

    /** 自然滚动（内容跟着手指走），所有设备共用一个设置。 */
    void setNaturalScroll(boolean on) {
        tuning.naturalScroll = on;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (pad == null) return super.onTouchEvent(e);
        if (!used && e.getActionMasked() == MotionEvent.ACTION_DOWN) {
            used = true;
            invalidate();
        }
        tuning.systemPointerAcceleration = systemPointerRoute != null && systemPointerRoute.getAsBoolean();
        tuning.rightDrag = rightDrag != null && rightDrag.test(e.getMetaState());
        // UHID stamps reports at delivery. Replaying merged pointer samples there as a burst
        // would change Android's measured velocity; two-finger scroll still uses the actual history.
        if (tuning.desktopPad && (!tuning.systemPointerAcceleration || e.getPointerCount() == 2)
                && e.getActionMasked() == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < e.getHistorySize(); i++) {
                long time = e.getHistoricalEventTime(i);
                if (time > lastSampleAt && time < e.getEventTime()) {
                    pad.onTouch(MotionTouches.fill(touches, e, i));
                    lastSampleAt = time;
                }
            }
            if (e.getEventTime() <= lastSampleAt) return true;
        }
        pad.onTouch(MotionTouches.fill(touches, e));
        lastSampleAt = e.getEventTime();
        if (primaryTap) {
            primaryTap = false;
            performClick();
        }
        return true;
    }

    /** 手势做不完了（INPUT.md §2 cancel）：按着的都松开。 */
    void cancel() {
        if (pad != null) pad.cancel();
    }

    @Override protected void onDetachedFromWindow() {
        if (pad != null) pad.cancel();
        super.onDetachedFromWindow();
    }
}
