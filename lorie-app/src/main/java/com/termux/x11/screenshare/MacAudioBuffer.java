// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.media.AudioTrack;

/** Retain full capacity. Increase the write limit on trouble, shrink only after a flush. */
final class MacAudioBuffer {
    private static final int[] MS={80,120,160,200};
    private int level, previousUnderruns;
    private long stableSince, lastChange;
    private boolean disabled;
    private int prime=AudioPlayout.PRIME_FRAMES;

    int targetFrames() { return MS[level]*(AudioPlayout.RATE/1000); }
    int primeFrames() { return prime; }
    boolean observe(int underruns, long now, boolean flushed) {
        if (disabled) return false;
        int previous=level;
        if (underruns>previousUnderruns) {
            stableSince=now;
            if (previousUnderruns==0 || now-lastChange>=500)
                level=Math.min(MS.length-1,level+1);
        } else if (flushed && level>0 && now-stableSince>=30000) {
            level--;
            stableSince=now;
        }
        previousUnderruns=underruns;
        if (previous==level) return false;
        lastChange=now;
        return true;
    }

    void apply(AudioTrack track) {
        if (disabled) return;
        try {
            int actual=track.setBufferSizeInFrames(targetFrames());
            if (actual>0) {
                // A blocking pre-fill must never exceed the effective capacity.
                prime=Math.max(1,Math.min(AudioPlayout.PRIME_FRAMES,
                        Math.min(actual,targetFrames())-2*AudioPlayout.FRAME));
                return;
            }
        } catch (IllegalStateException | UnsupportedOperationException ignored) { }
        disabled=true;
        prime=Math.min(prime,Math.max(1,track.getBufferSizeInFrames()-2*AudioPlayout.FRAME));
    }
}
