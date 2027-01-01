// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.Chronometer;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import com.termux.x11.app.R;

/** Phone-only controls. The captured surface is a sibling, never the toolbar's parent. */
@android.annotation.SuppressLint("ViewConstructor") // Built inside the phone controller with its active capture session.
final class CaptureToolbar extends LinearLayout {
    private final FloatingGrip grip;
    private final Runnable options;
    private final PhoneControlBar rail;
    private final DesktopCapture capture;
    private final ImageButton shot, more, close;
    private final Chronometer record;
    private final int gap;
    private boolean playing;

    CaptureToolbar(PhoneFunctionKeys keys, PhoneControlBar rail, DesktopCapture capture, Runnable options, Runnable hide) {
        super(keys.getContext());
        FrameLayout root=(FrameLayout)keys.getParent();
        this.options=options;
        this.rail=rail;
        this.capture=capture;
        gap=dp(ClassicTheme.FLOAT_MARGIN_DP);
        setVisibility(GONE);
        setClickable(true);
        setGravity(Gravity.CENTER_VERTICAL);
        setPadding(dp(2),dp(2),dp(2),dp(2));
        grip=new FloatingGrip(this,"capture");
        addView(grip,dp(ClassicTheme.KEY_GRIP_DP),-1);
        shot=button(R.drawable.xu_camera,capture::screenshot);
        record=new Chronometer(getContext());
        record.setGravity(Gravity.CENTER);
        record.setTextSize(13);
        record.setTextColor(Color.WHITE);
        record.setMinWidth(dp(86));
        record.setSingleLine(true);
        record.setBackground(new RippleDrawable(ColorStateList.valueOf(0x40ffffff),
                shape(0xffb52137),null));
        record.setFontFeatureSettings("tnum");
        record.setCompoundDrawablePadding(dp(4));
        record.setPadding(dp(8),0,dp(8),0);
        addView(record,new LayoutParams(-2,-1));
        more=button(R.drawable.xu_pad_more,options);
        close=button(R.drawable.xd_ic_close,hide);
        // Remain below the controller's black sleep cover, even when created after it.
        root.addView(this,root.indexOfChild(keys)+1,new FrameLayout.LayoutParams(-2,dp(ClassicTheme.TARGET_DP)));
        View.OnLayoutChangeListener resize=(v,l,t,r,b,ol,ot,or,ob)->place();
        root.addOnLayoutChangeListener(resize);
        rail.addOnLayoutChangeListener(resize);
    }

    private int dp(int value) { return Style.dp(getContext(),value); }

    private ImageButton button(int image,Runnable click) {
        ImageButton view=new ImageButton(getContext());
        view.setImageResource(image);
        view.setPadding(dp(11),dp(11),dp(11),dp(11));
        view.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
        view.setOnClickListener(v -> click.run());
        addView(view,dp(44),-1);
        return view;
    }

    private static void label(View v, String text) {
        v.setContentDescription(text);
        v.setTooltipText(text);
    }

    private GradientDrawable shape(int color) {
        GradientDrawable bg=new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(dp(ClassicTheme.FLOAT_RADIUS_DP));
        return bg;
    }

    void style(Context labels,boolean dark) {
        GradientDrawable bg=shape(ClassicTheme.keySurface(dark));
        bg.setStroke(Math.max(1,dp(1)),ClassicTheme.keyGrip(dark));
        setBackground(bg);
        grip.setTextColor(ClassicTheme.keyGrip(dark));
        label(grip,labels.getString(R.string.xu_capture_drag));
        label(shot,labels.getString(R.string.xu_screenshot));
        label(more,labels.getString(R.string.xd_pad_capture));
        label(close,labels.getString(R.string.xu_capture_hide));
        for (ImageButton button:new ImageButton[]{shot,more,close}) {
            button.setColorFilter(ClassicTheme.keyText(dark));
            button.setBackground(new RippleDrawable(ColorStateList.valueOf(ClassicTheme.press(dark)),
                    null,shape(Color.WHITE)));
        }
        update(labels);
    }

    void update(Context labels) {
        boolean live=capture.recording(), saving=capture.busy();
        shot.setEnabled(!capture.takingPhoto());
        shot.setAlpha(shot.isEnabled()?1f:.45f);
        record.stop();
        record.setEnabled(!saving);
        record.setAlpha(saving?.55f:1f);
        Drawable icon=getContext().getDrawable(live?R.drawable.xu_record_stop:R.drawable.xu_record).mutate();
        icon.setBounds(0,0,dp(19),dp(19));
        Drawable sound=null;
        if (live && capture.withSound()) {
            sound=getContext().getDrawable(R.drawable.xd_ic_sound).mutate();
            sound.setBounds(0,0,dp(16),dp(16));
        }
        record.setCompoundDrawablesRelative(icon,null,sound,null);
        label(record,labels.getString(live?R.string.xu_record_stop:
                saving?R.string.xu_record_saving:capture.wirelessOutput()?R.string.xu_record_short:R.string.xu_record_start));
        if (live) {
            record.setBase(capture.startedAt());
            record.start();
        } else record.setText(saving?"…":labels.getString(R.string.xu_record_short));
        record.setOnClickListener(v -> {
            if (live) capture.stop();
            else if (capture.wirelessOutput()) options.run();
            else capture.start(false);
        });
    }

    @Override protected void onLayout(boolean changed,int l,int t,int r,int b) {
        super.onLayout(changed,l,t,r,b);
        place();
    }

    void playing(boolean active) {
        playing=active;
        place();
    }

    private void place() {
        if (getVisibility()!=VISIBLE || getWidth()==0) return;
        View root=(View)getParent();
        boolean side=rail.getOrientation()==VERTICAL;
        int left=side && rail.getLeft()==0 ? rail.getRight() : 0;
        int right=side && rail.getLeft()>0 ? rail.getLeft() : root.getWidth();
        int top=side ? 0 : rail.getBottom();
        int bottom=root.getHeight()-getHeight()-gap;
        // The standard pad leaves a strip between the left shoulder buttons and stick.
        boolean besidePad=side && playing;
        int resetY=besidePad ? Math.round(root.getHeight()*.3075f-getHeight()/2f) : bottom;
        grip.bounds(left+gap,top+gap,right-left-getWidth()-2*gap,bottom-top-gap,
                besidePad ? 0f : .5f,resetY);
    }
}
