// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

public final class PhoneSlotsCheck {
    private static void inset(int reach,int gap,int render,int expected){
        int actual=PhoneSlots.panelInset(reach,gap,render);
        if(actual!=expected) throw new AssertionError(reach+" / "+gap+" / "+render+" -> "+actual);
    }
    public static void main(String[] args) {
        // Portrait 1440px at 50%, including a stale edge from a 2.5x zoom during resume.
        inset(0,0,50,0);
        inset(0,-2160,50,0);
        inset(0,-720,100,0);
        // Landscape: exposed corner, partial overlap, toolbar covering a corner, and rotation.
        inset(31,0,50,16);
        inset(31,10,67,15);
        inset(31,140,100,0);
        inset(31,-120,100,31);
        System.out.println("PASS panel insets");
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
