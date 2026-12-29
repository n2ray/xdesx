package com.termux.x11;

import android.graphics.Point;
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
    private ParcelFileDescriptor active, waiting;
    private boolean cancelled;

    // Available from the phone even when the previous desktop Surface no
    // longer exists. Enqueue only. The X server checks the current WM owner.
    static boolean useXRender() {
        ICmdEntryInterface server = MainActivity.verifiedServer;
        if (server == null) return false;
        try {
            server.windowCommand(0, XWindows.USE_XRENDER);
            return true;
        } catch (android.os.RemoteException | RuntimeException e) {
            Log.w("XDesX", "Cannot request XRender", e);
            return false;
        }
    }

    // Called after the menu service checked the peer UID and desktop generation.
    synchronized void start(LocalSocket peer, boolean scene) throws IOException {
        if (scene) peer.setSoTimeout(0); // A static desktop may be idle indefinitely.
        if (active != null) {
            // A replacement output may become usable before the old worker
            // finishes retiring its last transaction. Keep at most one peer.
            if (scene && cancelled && waiting == null)
                waiting = ParcelFileDescriptor.dup(peer.getFileDescriptor());
            return;
        }
        begin(ParcelFileDescriptor.dup(peer.getFileDescriptor()), scene);
    }

    private void begin(ParcelFileDescriptor peer, boolean scene) {
        active = peer;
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
        Surface output = view == null ? null : scene ? view.bindLive(stop, DesktopExperiment.motion(), DesktopExperiment.trace()) : view.bindProbe(stop);
        if (output == null) {
            finish();
            return;
        }
        Rect viewport = scene ? view.liveViewport() : null;
        Point desktop = scene ? view.screenSize() : null;
        int fd = active.getFd();
        boolean gpu = scene && DesktopExperiment.gpu();
        new Thread(() -> {
            try {
                System.loadLibrary("xdesx_android_frame");
                if (scene) {
                    // Every desktop frame waits for this thread, like the other display workers.
                    android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_DISPLAY);
                    if (!gpu) activeViewer=view;
                    boolean done = live(output, fd, viewport.left, viewport.top,
                            viewport.width(), viewport.height(), desktop.x, desktop.y, gpu);
                    Log.i("XDesX", "Window layers " + (done ? "closed" : "disconnected"));
                    return;
                }
                boolean done = present(output, fd);
                Log.i("XDesX", "Surface probe " + (done ? "completed" : "aborted"));
            } catch (LinkageError | RuntimeException e) {
                Log.w("XDesX", "Surface probe unavailable", e);
            } finally {
                if (scene) activeViewer=null;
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
        if (waiting != null) {
            try { waiting.close(); } catch (IOException ignored) { }
            waiting = null;
        }
        if (active == null) return;
        try { Os.shutdown(active.getFileDescriptor(), OsConstants.SHUT_RDWR); }
        catch (ErrnoException ignored) { }
    }

    private synchronized void finish() {
        try { active.close(); } catch (IOException ignored) { }
        active = null;
        if (waiting != null) {
            ParcelFileDescriptor next = waiting;
            waiting = null;
            begin(next, true);
        }
    }

    static volatile boolean keyRate;
    private static volatile LorieView activeViewer;
    private static native void typingRate(int hz);

    static void typing(LorieView viewer) {
        if (!keyRate || activeViewer!=viewer || viewer==null) return;
        android.view.Display d=viewer.getDisplay();
        if (d==null || !d.isValid() || !viewer.hasWindowFocus()) return;
        try {
            int hz=Math.round(LorieView.desktopRate(d,d.getDisplayId()));
            if (hz>=90) typingRate(Math.min(120,hz));
        } catch (RuntimeException | LinkageError unavailable) {
            keyRate=false;
            Log.w("XDesX","Typing refresh unavailable",unavailable);
        }
    }

    private static native boolean live(Surface output, int fd, int x, int y, int width, int height,
                                       int desktopWidth, int desktopHeight, boolean gpu);
    private static native boolean present(Surface output, int fd);
}
