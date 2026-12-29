// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

/** State owned by one AudioTrack writer. All positions are stereo PCM frames. */
final class MacPlayout {
    private static final long MS=1_000_000L;
    private long started, position=-1, timestamp, lastAnchor;
    private int previousUnderruns;
    long primeBase;

    static boolean hasPcm(boolean playing,long written) {
        return playing || written>0;
    }

    void start(long now) {
        started=now;
        position=-1;
        timestamp=lastAnchor=0;
    }

    // Reject the previous route's timestamp, a stopped mixer and an implausible
    // extrapolation. Compare the low 32 bits across the AudioTrack head wrap.
    boolean advancing(long frames,long at,long written,long now) {
        long queued=(int)(written-frames);
        if (at<started || at>now+50*MS || now-at>250*MS ||
                queued < -AudioPlayout.RATE/10 || queued>AudioPlayout.RATE/2) return false;
        if (position>=0 && at<=timestamp) return false;
        long dt=at-timestamp;
        long df=(int)(frames-position);
        boolean valid=position>=0 && df>0 && dt<=500*MS &&
                Math.abs(df*1_000_000_000L/AudioPlayout.RATE-dt)<=15*MS;
        position=frames & 0xffffffffL;
        timestamp=at;
        if (valid) lastAnchor=now;
        return valid;
    }

    long speakerTime(long written) {
        return timestamp+(int)(written-position)*1_000_000_000L/AudioPlayout.RATE;
    }

    boolean stale(long now) { return lastAnchor!=0 && now-lastAnchor>300*MS; }

    // Pause on an actual empty track, keeping all remaining PCM. Merely
    // increasing capacity would never build reserve on a real-time stream.
    boolean refill(int underruns,long written,int head,int capacity) {
        boolean grew=underruns>previousUnderruns;
        previousUnderruns=underruns;
        int remaining=(int)(written-head);
        if (!grew || remaining<0 || remaining>AudioPlayout.FRAME ||
                capacity<4*AudioPlayout.FRAME) return false;
        primeBase=written;
        return true;
    }
}
