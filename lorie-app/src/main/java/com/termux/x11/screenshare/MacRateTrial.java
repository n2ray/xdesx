// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;

/** A single upgrade attempt per connection. Only new media can satisfy the probe. */
final class MacRateTrial {
    private volatile int previousEpoch;
    private volatile long firstPts;
    private volatile boolean pending, high;

    private int audioStart, windowEpoch, lastStamp, firstStamp, frames, streak;
    private long startNs;
    private volatile boolean proven;
    boolean high() { return high; }
    boolean proven() { return proven; }
    void start(int epoch) { start(epoch,0); }
    synchronized void start(int epoch,int underruns) {
        audioStart=underruns;
        startNs=0;
        streak=0;
        proven=false;
        previousEpoch=epoch;
        firstPts=Long.MAX_VALUE;
        pending=true;
        high=true;
    }
    boolean pending() { return pending; }
    boolean accepts(int epoch) { return !pending || epoch!=previousEpoch; }
    synchronized void submitting(int epoch,long pts) {
        if (pending && epoch!=previousEpoch && firstPts==Long.MAX_VALUE) firstPts=pts;
    }
    synchronized boolean rendered(long pts) {
        if (pending && (firstPts==Long.MAX_VALUE || pts<firstPts)) return false;
        pending=false;
        return true;
    }
    synchronized boolean fallback() {
        if (!pending) return false;
        high=false;
        pending=false;
        return true;
    }
    // A refreshed display is not proof of a high-rate sender. Require two
    // consecutive windows above 65 fps in BOTH local and sender time.
    synchronized void sample(int epoch,int stamp,int hz,long arrival) {
        if (!high || pending || proven || hz<=0 || epoch==previousEpoch) return;
        if (startNs==0 || epoch!=windowEpoch || arrival-startNs>3_000_000_000L ||
                stamp-lastStamp<0) {
            startNs=arrival;
            firstStamp=lastStamp=stamp;
            windowEpoch=epoch;
            frames=streak=0;
            return;
        }
        if (stamp==lastStamp || arrival<=startNs) return;
        frames++;
        lastStamp=stamp;
        long elapsed=arrival-startNs;
        if (elapsed<1_500_000_000L) return;
        long ticks=stamp-firstStamp;
        if (ticks>0 && ticks*2>=hz && frames*1_000_000_000L>65*elapsed &&
                (long)frames*hz>65*ticks) streak++;
        else streak=0;
        proven=streak>=2;
        startNs=arrival;
        firstStamp=stamp;
        frames=0;
    }

    synchronized void restore() {
        pending=false;
        high=false;
    }

    synchronized boolean withdraw(int underruns,boolean expired) {
        if (!high || pending || (underruns-audioStart<2 && (!expired || proven))) return false;
        restore();
        return true;
    }

    void mode(ByteBuffer out) {
        // Only overwrite the refresh field of the existing single-mode message.
        if (high) out.putDouble(120.0);
    }
}
