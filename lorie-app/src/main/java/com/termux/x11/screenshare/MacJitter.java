// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

/** Estimate late PCM delivery relative to the 10 ms source cadence.
 * Adjust reserve at onset and starvation, never insert a pause just to grow it. */
final class MacJitter {
    private static final long MS=1_000_000L;
    private long previous, changed, lastXrun, late;
    private volatile int reserve=3;

    int units() { return reserve; }

    synchronized void decoded(long now,int frames) {
        if (changed==0) changed=now;
        if (previous!=0 && now>previous && now-previous<500*MS) {
            long delta=now-previous-frames*1_000_000_000L/AudioPlayout.RATE;
            late=Math.min(80*MS,Math.max(0,late-late/32+delta));
            int wanted=2+(int)((late+9*MS-1)/(10*MS));
            if (wanted>reserve) {
                reserve=Math.min(9,wanted);
                changed=now;
            } else if (reserve>2 && now-changed>=5_000*MS) {
                reserve--;
                changed=now;
            }
        } else late=0;
        previous=now;
    }

    synchronized void starved(long now) {
        if (lastXrun==0 || now-lastXrun>=500*MS) {
            reserve=Math.min(9,reserve+1);
            lastXrun=now;
        }
        changed=now;
    }
}
