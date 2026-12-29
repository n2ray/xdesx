// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.media.AudioTrack;
import android.os.Build;

/** Retain full capacity. Increase the write limit on trouble, shrink only after a flush. */
final class MacAudioBuffer {
    private static final int[] MS={40,60,80,120,160,200};
    private final int floor;

    MacAudioBuffer() { this(false); }

    MacAudioBuffer(boolean fast) {
        level=floor=fast ? 0 : 2;
    }

    boolean fast() { return floor==0 && !disabled && level<2; }

    int primeFor(int actual) {
        return Math.max(1,Math.min(AudioPlayout.PRIME_FRAMES,
                Math.min(actual,targetFrames())-2*AudioPlayout.FRAME));
    }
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
        } else if (flushed && level>floor && now-stableSince>=30000) {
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
                prime=primeFor(actual);
                // The mixer can otherwise keep waiting for the full track after play().
                // Restore a larger threshold on recovery too, without discarding PCM.
                if (floor==0 && Build.VERSION.SDK_INT>=31) {
                    try {
                        track.setStartThresholdInFrames(fast() ? prime : Math.min(actual,targetFrames()));
                    } catch (IllegalArgumentException | IllegalStateException | UnsupportedOperationException ignored) {
                        // An older route can still start at its effective buffer size.
                    }
                }
                return;
            }
        } catch (IllegalArgumentException | IllegalStateException | UnsupportedOperationException ignored) { }
        disabled=true;
        prime=Math.min(prime,Math.max(1,track.getBufferSizeInFrames()-2*AudioPlayout.FRAME));
    }
}
