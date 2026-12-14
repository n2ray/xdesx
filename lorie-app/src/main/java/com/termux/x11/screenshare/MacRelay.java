package com.termux.x11.screenshare;

import com.termux.x11.mac.Passthrough;
import java.util.Arrays;

/** One fullscreen visit. The media consumer owns forwarding; the UI may revoke it at any time. */
final class MacRelay {
    final int display;
    final boolean hevc;
    private final long started;
    private long retryAt;
    // The Mac media reader owns these. Count assembled access units before
    // handoff gating, independently of the phone's transport and decoder.
    private long sampleStartNs, lastSourceNs, longestGapNs;
    private int sourceFrames, sourceKeys;
    private final Passthrough.Provider provider;
    private final Runnable request;
    private volatile Passthrough output;
    private volatile boolean failed, closed;
    private byte[] config;

    MacRelay(Passthrough.Provider provider, int display, boolean hevc, long now, Runnable request) {
        this.provider = provider;
        this.display = display;
        this.hevc = hevc;
        this.started = now;
        retryAt = now + 900;
        this.request = request;
    }

    boolean failed(long now) {
        Passthrough p = output;
        if (p == null && now >= retryAt && now - started <= 4500) {
            retryAt = now + 900;
            requestKey();
        }
        return failed || (p != null && !p.alive()) || (confirmed() == null && now - started > 4500);
    }

    Passthrough confirmed() {
        Passthrough p = output;
        return !closed && !failed && p != null && p.confirmed() ? p : null;
    }

    void requestKey() {
        if (!closed && !failed) request.run();
    }

    /** Return the old owner for teardown off the main thread. A racing open closes itself. */
    synchronized Passthrough revoke() {
        closed = true;
        Passthrough p = output;
        output = null;
        return p;
    }

    private void countSource(long ns, boolean key) {
        if (sampleStartNs == 0) {
            sampleStartNs = lastSourceNs = ns;
            return;
        }
        longestGapNs = Math.max(longestGapNs, ns - lastSourceNs);
        lastSourceNs = ns;
        sourceFrames++;
        if (key) sourceKeys++;
        long elapsed = ns - sampleStartNs;
        if (elapsed < 2_000_000_000L) return;
        android.util.Log.i("XdesxScreenShare", "Mac direct source_fps="
                + Math.round(sourceFrames * 1e10 / elapsed) / 10f + " keyframes=" + sourceKeys
                + " max_gap_ms=" + longestGapNs / 1e6);
        sampleStartNs = ns;
        sourceFrames = sourceKeys = 0;
        longestGapNs = 0;
    }

    boolean forward(byte[] bytes, int size, long ns, boolean key, int w, int h) {
        return forward(bytes, size, ns, ns, key, w, h);
    }

    boolean forward(byte[] bytes, int size, long ns, long sourceNs, boolean key, int w, int h) {
        if (closed || failed) return false;
        countSource(ns, key);
        Passthrough p = output;
        if (key) {
            byte[] params = DirectPicture.config(bytes, size, hevc);
            if (params == null) { failed = true; return false; }
            if (p == null) {
                if (!provider.accepts(w, h)) { failed = true; return false; }
                p = provider.open(display, this::requestKey);
                if (p == null) { failed = true; return false; }
                synchronized (this) {
                    if (!closed) output = p;
                    else { p.end(); return false; }
                }
            }
            if (config == null) {
                config = params;
                if (!p.parameters(params, w, h)) { failed = true; return false; }
            } else if (!Arrays.equals(params, config)) { failed = true; return false; }
        }
        if (closed || p == null || !p.alive()) return false;
        if (p.frame(bytes, size, (p.directSound() ? sourceNs : ns) / 1000, key)) return true;
        requestKey();
        return false;
    }
}
