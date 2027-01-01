// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.lang.ref.WeakReference;

/** The requesting phone, retiring native worker and repainted WM must agree on one live surface. */
final class CaptureLease<T> extends WeakReference<T> {
    private final int pid;
    private boolean requested, repainted, closed, clean;

    CaptureLease(T surface, int pid) {
        super(surface);
        this.pid = pid;
    }

    synchronized boolean canRequest() { return !closed && !requested; }
    synchronized void request() { if (!closed) requested = true; }
    synchronized void cancel() { requested = false; }

    synchronized void rendered(int sender) {
        if (requested && sender == pid) repainted = true;
    }

    synchronized void closed(boolean done) {
        closed = true;
        clean = done && requested;
    }

    synchronized boolean ready() { return requested && repainted && clean; }
}
