package com.termux.x11;

import android.graphics.Rect;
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

/** The one-shot diagnostic and the live scene share an exclusive output lease. */
final class SurfaceProbe {
    private final Handler main = new Handler(Looper.getMainLooper());
    private ParcelFileDescriptor active;
    private boolean cancelled;

    // Called after the menu service checked the peer UID and desktop generation.
    synchronized void start(LocalSocket peer, boolean scene) throws IOException {
        if (active != null) return;
        if (scene) peer.setSoTimeout(0); // A static desktop may be idle indefinitely.
        active = ParcelFileDescriptor.dup(peer.getFileDescriptor());
        cancelled = false;
        if (!main.post(() -> bind(scene))) finish();
    }

    private synchronized void bind(boolean scene) {
        LorieView view = cancelled ? null : DesktopInput.view();
        ParcelFileDescriptor lease = active;
        Runnable stop = () -> {
            synchronized (SurfaceProbe.this) {
                if (active == lease) cancel();
            }
        };
        Surface output = view == null ? null : scene ? view.bindLive(stop) : view.bindProbe(stop);
        if (output == null) {
            finish();
            return;
        }
        Rect viewport = scene ? view.liveViewport() : null;
        int fd = active.getFd();
        new Thread(() -> {
            try {
                System.loadLibrary("xdesx_android_frame");
                if (scene) {
                    boolean done = live(output, fd, viewport.left, viewport.top,
                            viewport.width(), viewport.height());
                    Log.i("XDesX", "Window layers " + (done ? "closed" : "disconnected"));
                    return;
                }
                boolean done = present(output, fd);
                Log.i("XDesX", "Surface probe " + (done ? "completed" : "aborted"));
            } catch (LinkageError | RuntimeException e) {
                Log.w("XDesX", "Surface probe unavailable", e);
            } finally {
                main.post(() -> {
                    if (scene) view.unbindLive(stop);
                    else view.unbindProbe(stop);
                });
                finish();
            }
        }, scene ? "xdesx-window-layers" : "xdesx-surface-probe").start();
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

    private static native boolean live(Surface output, int fd, int x, int y, int width, int height);
    private static native boolean present(Surface output, int fd);
}
