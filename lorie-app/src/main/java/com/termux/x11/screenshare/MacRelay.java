package com.termux.x11.screenshare;

import com.termux.x11.mac.Passthrough;
import java.util.Arrays;

/** One fullscreen visit. The media consumer owns forwarding; the UI may revoke it at any time. */
final class MacRelay {
    final int display;
    final boolean hevc;
    private final long started;
    private long retryAt;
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

    boolean forward(byte[] bytes, int size, long ns, boolean key, int w, int h) {
        if (closed || failed) return false;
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
        if (p.frame(bytes, size, ns/1000, key)) return true;
        requestKey();
        return false;
    }
}
