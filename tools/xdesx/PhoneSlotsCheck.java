// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

public final class PhoneSlotsCheck {
    public static void main(String[] args) {
        int cases=0;
        for(int span:new int[]{320,360,390,412}) for(int center:new int[]{34,span/2,span-34,-1})
            for(int rail=0;rail<=1;rail++) for(int count=4+rail;count<=6+rail;count++) {
                int gap=8+(rail==1?4:6);
                int start=center<0?span:center-gap, tail=center<0?0:span-center-gap;
                int visible=Math.min(count,PhoneSlots.capacity(start,tail,44));
                int left=PhoneSlots.leading(start,tail,visible,44);
                if(left*44>start || (visible-left)*44>tail || visible<4 || left<0 || left>visible)
                    throw new AssertionError(span+" / "+center+" / "+count);
                cases++;
            }
        System.out.println("PASS "+cases+" cutout layouts");
    }
}
