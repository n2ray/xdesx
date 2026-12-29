// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;

/** A single upgrade attempt per connection. Only new media can satisfy the probe. */
final class MacRateTrial {
    private volatile int previousEpoch;
    private volatile long firstPts;
    private volatile boolean pending, high;

    void start(int epoch) {
        previousEpoch=epoch;
        firstPts=Long.MAX_VALUE;
        pending=true;
        high=true;
    }
    boolean pending() { return pending; }
    boolean accepts(int epoch) { return !pending || epoch!=previousEpoch; }
    void submitting(int epoch,long pts) {
        if (pending && epoch!=previousEpoch && firstPts==Long.MAX_VALUE) firstPts=pts;
    }
    boolean rendered(long pts) {
        if (pending && (firstPts==Long.MAX_VALUE || pts<firstPts)) return false;
        pending=false;
        return true;
    }
    boolean fallback() {
        if (!pending) return false;
        high=false;
        pending=false;
        return true;
    }
    void mode(ByteBuffer out) {
        // Only overwrite the refresh field of the existing single-mode message.
        if (high) out.putDouble(120.0);
    }
}
