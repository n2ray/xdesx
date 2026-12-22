// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.graphics.Rect;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;

/** Layout only. The controller supplies actions in their existing order. */
final class PhoneControlBar extends LinearLayout {
    private final Rect camera = new Rect();
    private final int[] location = new int[2];

    PhoneControlBar(Context context) {
        super(context);
        setGravity(Gravity.CENTER);
    }

    void setCutout(Rect cutout) {
        if (!camera.equals(cutout)) {
            camera.set(cutout);
            requestLayout();
        }
    }

    @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
        super.onLayout(changed, l, t, r, b);
        int count = getChildCount();
        if (count == 0) return;
        getLocationInWindow(location);
        boolean rail = getOrientation() == VERTICAL;
        int span = rail ? getHeight() : getWidth();
        int start = span, end = span;
        boolean intersects = rail
                ? camera.left < location[0] + getWidth() && camera.right > location[0]
                : camera.top < location[1] + getHeight() && camera.bottom > location[1];
        if (!camera.isEmpty() && intersects) {
            int guard = Style.dp(getContext(), rail ? ClassicTheme.RAIL_GUARD_DP : ClassicTheme.STRIP_GUARD_DP);
            int near = rail ? camera.top - location[1] : camera.left - location[0];
            int far = rail ? camera.bottom - location[1] : camera.right - location[0];
            start = Math.max(0, Math.min(span, near - guard));
            end = Math.max(start, Math.min(span, far + guard));
        }
        int minimum=Style.dp(getContext(),PhoneSlots.MIN_DP);
        int tail=span-end;
        int keep=Math.max(1,Math.min(count,PhoneSlots.capacity(start,tail,minimum)));
        int before=PhoneSlots.leading(start,tail,keep,minimum);
        // Keep children attached so More can invoke the same actions. Re-evaluate only on layout.
        int hidden=0;
        for(int rank=0;rank<count-keep;rank++){
            int candidate=-1;
            for(int i=0;i<count;i++){
                if((hidden & (1<<i))==0 && (candidate<0 ||
                        (Integer)getChildAt(i).getTag()<(Integer)getChildAt(candidate).getTag()))candidate=i;
            }
            hidden|=1<<candidate;
        }
        int maxSize = Style.dp(getContext(), rail ? ClassicTheme.RAIL_BUTTON_DP : ClassicTheme.STRIP_BUTTON_DP);
        int i=0;
        for (int index=0;index<count;index++) {
            View key=getChildAt(index);
            if((hidden & (1<<index))!=0){
                key.setVisibility(INVISIBLE);
                key.layout(0,0,0,0);
                continue;
            }
            key.setVisibility(VISIBLE);
            boolean first = i < before;
            int slots = first ? before : keep - before;
            int slot = first ? i : i - before;
            int space = first ? start : span - end;
            int size = Math.min(maxSize, space / slots);
            int offset = (first ? 0 : end) + (space - size * slots) / 2 + slot * size;
            if (rail) key.layout(0, offset, getWidth(), offset + size);
            else key.layout(offset, 0, offset + size, getHeight());
            i++;
        }
    }
}
