// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.graphics.Bitmap;
import android.media.MediaFormat;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.Display;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.Toast;
import com.termux.x11.app.R;
import java.io.IOException;

/** Main-thread controls for one explicitly selected desktop output. No audio or display-0 fallback. */
final class DesktopCapture implements SurfaceHolder.Callback, AutoCloseable {
    private final Context context;
    private final WirelessDisplay wireless;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Runnable changed;
    private int display = Display.INVALID_DISPLAY;
    private SurfaceView view;
    private Request movie, still;
    private boolean closed;
    private Uri saved;

    DesktopCapture(Context context, Runnable changed) {
        this.context = context.getApplicationContext();
        wireless = WirelessDisplay.get(context);
        this.changed = changed;
    }

    void source(int id, SurfaceView surface) {
        if (closed || (display == id && view == surface)) return;
        cancel();
        if (view != null) view.getHolder().removeCallback(this);
        display = id;
        view = surface;
        if (view != null) view.getHolder().addCallback(this);
        changed.run();
    }

    @Override public void surfaceCreated(SurfaceHolder holder) { changed.run(); }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (view != null && holder == view.getHolder()) {
            cancel();
            changed.run();
        }
    }
    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        if (view != null && holder == view.getHolder()) {
            cancel();
            changed.run();
        }
    }

    boolean available() {
        if (closed || display <= Display.DEFAULT_DISPLAY) return false;
        if (display == WirelessDisplay.displayId()) return wireless.captureReady(display);
        if (view == null || !view.isShown() || view.getDisplay() == null) return false;
        int target = view.getDisplay().getDisplayId();
        boolean phone = target == Display.DEFAULT_DISPLAY && view.getParent() instanceof PhoneDesktopViewport
                && ((PhoneDesktopViewport) view.getParent()).screen == view;
        return (phone || (target == display && view instanceof LorieView)) &&
                view.getHolder().getSurface().isValid() && !view.getHolder().getSurfaceFrame().isEmpty();
    }

    boolean takingPhoto() { return still != null; }
    boolean recording() { return movie != null && !movie.queue.closed(); }
    boolean busy() { return movie != null && movie.queue.closed(); }
    long startedAt() { return recording() ? movie.started : 0; }
    Uri lastSaved() { return saved; }

    void start() { begin(false); }
    void screenshot() { begin(true); }

    private void begin(boolean photo) {
        if ((photo ? still : movie) != null || closed) return;
        if (!available()) { message(R.string.capture_unavailable); return; }
        Request job = new Request(photo, display == WirelessDisplay.displayId() ? null :
                new SurfaceCapture(view.getHolder(), ui));
        if (job.local == null && !wireless.capture(display, job.queue, photo)) {
            message(R.string.capture_unavailable);
            return;
        }
        if (photo) still = job;
        else movie = job;
        new Thread(job, photo ? "xdesx-screenshot" : "xdesx-recorder").start();
        changed.run();
    }

    void stop() {
        if (movie == null) return;
        movie.cancel();
        changed.run();
    }

    private void cancel() {
        if (movie != null) movie.cancel();
        if (still != null) still.cancel();
    }

    @Override public void close() {
        source(Display.INVALID_DISPLAY, null);
        closed = true;
    }

    private void message(int id) { Toast.makeText(context, id, Toast.LENGTH_SHORT).show(); }

    private final class Request implements Runnable {
        final long started = SystemClock.elapsedRealtime();
        final CaptureQueue<MediaFormat> queue = new CaptureQueue<>();
        final SurfaceCapture local;
        final boolean photo;
        volatile boolean cancelled;
        boolean lowSpace;

        Request(boolean photo, SurfaceCapture local) {
            this.photo = photo;
            this.local = local;
        }

        void cancel() {
            cancelled = true;
            wireless.releaseCapture(queue);
        }

        @Override public void run() {
            Uri result = null;
            try (CaptureFiles file = new CaptureFiles(context, !photo)) {
                if (photo) {
                    if (cancelled) return;
                    Bitmap image;
                    if (local != null) image = local.still();
                    else {
                        CaptureQueue.Frame frame = queue.take(5000);
                        if (frame == null) throw new IOException("No wireless key frame");
                        image = CaptureFiles.still(context, queue.format(), frame);
                    }
                    try { if (!cancelled) file.png(image); }
                    finally { image.recycle(); }
                } else {
                    try (CaptureFiles.Movie output = file.movie()) {
                        if (local != null) lowSpace = local.record(output, queue::closed);
                        else writeCast(output);
                    }
                }
                if (!photo || !cancelled) result = file.publish();
            } catch (IOException | InterruptedException | RuntimeException e) {
                Log.w("XdesxCapture", "Desktop capture failed", e);
            } finally {
                wireless.releaseCapture(queue);
                Uri done = result;
                ui.post(() -> complete(done));
            }
        }

        private void writeCast(CaptureFiles.Movie output) throws InterruptedException {
            CaptureQueue.Frame frame = queue.take(5000);
            if (frame == null) return;
            output.begin(queue.format());
            do {
                output.write(frame);
                if (output.lowSpace()) { lowSpace = true; break; }
            } while ((frame = queue.take(5000)) != null);
        }

        private void complete(Uri result) {
            if (photo) still = null;
            else movie = null;
            if (closed) return;
            if (result != null) saved = result;
            if (result == null) {
                if (!photo || !cancelled) message(R.string.capture_failed);
            } else if (lowSpace || queue.overflow()) message(R.string.capture_limited);
            else message(photo ? R.string.capture_saved_photo : R.string.capture_saved_movie);
            changed.run();
        }
    }
}
