// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

/** Phone toolbar and desktop panel geometry. */
final class PhoneSlots {
    static final int MIN_DP=44;
    // Only physical corner overlap consumes desktop space. Offscreen pixels never add padding.
    static int panelInset(int reach,int gap,int renderPercent){
        int overlap=Math.max(0,reach-Math.max(0,gap));
        return (overlap*renderPercent+99)/100;
    }
    static int capacity(int start,int tail,int minimum){
        return start/minimum + tail/minimum;
    }
    static int leading(int start,int tail,int count,int minimum){
        int ideal=Math.round(count*(float)start/Math.max(1,start+tail));
        int low=Math.max(0,count-tail/minimum), high=Math.min(count,start/minimum);
        return high<low ? (start>=tail ? count : 0) : Math.max(low,Math.min(ideal,high));
    }
}
