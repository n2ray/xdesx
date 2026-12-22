// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Region;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.widget.FrameLayout;
import android.widget.TextView;

/**
 * Black over a shared screen whose Mac stopped sending (asleep after a while idle, owner 8 December: better than its
 * last frame left standing), with one card in the middle: "tap to wake", then "waking" until a picture comes. Over a
 * SurfaceView it keeps its whole area for itself (gatherTransparentRegion), or the picture would show through.
 */
public final class SleepCover extends FrameLayout {
    private final TextView card;

    public SleepCover(Context c) {
        this(c, null, c.getString(com.termux.x11.app.R.string.xdesx_name));
    }

    public SleepCover(Context c, Display d, String text) {
        super(c);
        setBackgroundColor(Color.BLACK);
        setClickable(true);
        Sizing.Shell s = Sizing.content(c, d);
        card = new TextView(c);
        card.setText(text);
        card.setTextColor(Style.TEXT);
        card.setTypeface(Typeface.DEFAULT_BOLD);
        card.setTextSize(TypedValue.COMPLEX_UNIT_PX, s.text(17));
        card.setBackground(Style.shell(s.density, 18));
        card.setPadding(s.dp(26), s.dp(18), s.dp(26), s.dp(18));
        addView(card, new LayoutParams(-2, -2, Gravity.CENTER));
    }

    public void text(String t) { card.setText(t); }

    @Override public boolean gatherTransparentRegion(Region region) {
        if (region != null && getVisibility() == VISIBLE) {
            int[] at = new int[2];
            getLocationInWindow(at);
            region.op(at[0], at[1], at[0] + getWidth(), at[1] + getHeight(), Region.Op.DIFFERENCE);
        }
        return true;
    }
}
