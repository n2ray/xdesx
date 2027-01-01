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
import android.view.SurfaceView;
import java.io.IOException;
import java.util.function.BooleanSupplier;

/** The one-shot diagnostic and the live scene share an exclusive output lease. */
final class SurfaceProbe {
    private final Handler main = new Handler(Looper.getMainLooper());
    private ParcelFileDescriptor active, waiting;
    private boolean cancelled;
    private int waitingPid;

    private static volatile CaptureLease<Surface> current;

    synchronized void rendered(int pid) {
        CaptureLease<Surface> lease = current;
        if (lease != null) lease.rendered(pid);
    }

    static boolean canSwitch(SurfaceView candidate) {
        CaptureLease<Surface> lease = current;
        return candidate != null && lease != null && lease.canRequest()
                && lease.get() == candidate.getHolder().getSurface();
    }

    static boolean xRenderReady(SurfaceView candidate) {
        CaptureLease<Surface> lease = current;
        return lease != null && lease.ready() && lease.get() == candidate.getHolder().getSurface();
    }

    static BooleanSupplier captureGuard(Surface surface) {
        CaptureLease<Surface> lease = current;
        if (lease != null && lease.get() == surface) return () -> lease == current && lease.ready();
        return () -> {
            CaptureLease<Surface> now = current;
            return now == null || now.get() != surface;
        };
    }

    // Available from the phone even when the previous desktop Surface no
    // longer exists. Enqueue only. The X server checks the current WM owner.
    static boolean useXRender() {
        ICmdEntryInterface server = MainActivity.verifiedServer;
        if (server == null) return false;
        CaptureLease<Surface> lease = current;
        if (lease != null) lease.request();
        try {
            server.windowCommand(0, XWindows.USE_XRENDER);
            return true;
        } catch (android.os.RemoteException | RuntimeException e) {
            if (lease != null) lease.cancel();
            Log.w("XDesX", "Cannot request XRender", e);
            return false;
        }
    }

    // Called after the menu service checked the peer UID and desktop generation.
    synchronized void start(LocalSocket peer, boolean scene, int pid) throws IOException {
        if (scene) peer.setSoTimeout(0); // A static desktop may be idle indefinitely.
        if (active != null) {
            // A replacement output may become usable before the old worker
            // finishes retiring its last transaction. Keep at most one peer.
            if (scene && cancelled && waiting == null) {
                waiting = ParcelFileDescriptor.dup(peer.getFileDescriptor());
                waitingPid = pid;
            }
            return;
        }
        begin(ParcelFileDescriptor.dup(peer.getFileDescriptor()), scene, pid);
    }

    private void begin(ParcelFileDescriptor peer, boolean scene, int pid) {
        active = peer;
        cancelled = false;
        if (!main.post(() -> bind(scene, pid))) finish();
    }

    private synchronized void bind(boolean scene, int pid) {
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
        CaptureLease<Surface> bound = new CaptureLease<>(output, pid);
        current = bound;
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
                    bound.closed(done);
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
        current = null;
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
            begin(next, true, waitingPid);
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
