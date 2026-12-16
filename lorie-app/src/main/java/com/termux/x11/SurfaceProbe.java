package com.termux.x11;

import android.net.LocalSocket;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import android.view.Surface;
import java.io.IOException;

/** One short, explicitly requested test on the current desktop output. */
final class SurfaceProbe {
    private final Handler main = new Handler(Looper.getMainLooper());
    private ParcelFileDescriptor active;
    private boolean cancelled;

    // Called after the menu service checked the peer UID and desktop generation.
    synchronized void start(LocalSocket peer) throws IOException {
        if (active != null) return;
        active = ParcelFileDescriptor.dup(peer.getFileDescriptor());
        cancelled = false;
        if (!main.post(this::bind)) finish();
    }

    private synchronized void bind() {
        LorieView view = cancelled ? null : DesktopInput.view();
        ParcelFileDescriptor lease = active;
        Runnable stop = () -> {
            synchronized (SurfaceProbe.this) {
                if (active == lease) cancel();
            }
        };
        Surface output = view == null ? null : view.bindProbe(stop);
        if (output == null) {
            finish();
            return;
        }
        int fd = active.getFd();
        new Thread(() -> {
            try {
                System.loadLibrary("xdesx_android_frame");
                boolean done = present(output, fd);
                Log.i("XDesX", "Surface probe " + (done ? "completed" : "aborted"));
            } catch (LinkageError | RuntimeException e) {
                Log.w("XDesX", "Surface probe unavailable", e);
            } finally {
                main.post(() -> view.unbindProbe(stop));
                finish();
            }
        }, "xdesx-surface-probe").start();
    }

    // Only the worker closes a live fd. A stale cancellation must not shut
    // down a later connection that happens to reuse the same descriptor.
    synchronized void cancel() {
        cancelled = true;
        if (active == null) return;
        try { Os.shutdown(active.getFileDescriptor(), OsConstants.SHUT_RDWR); }
        catch (ErrnoException ignored) { }
    }

    private synchronized void finish() {
        try { active.close(); } catch (IOException ignored) { }
        active = null;
    }

    private static native boolean present(Surface output, int fd);
}
