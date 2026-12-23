package com.termux.x11;

import android.graphics.Bitmap;
import android.graphics.PointF;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;

import java.io.ByteArrayOutputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Sample the real X sprite, including physical mouse motion. One outstanding write, no motion queue. */
final class CastCursor {
    private final WirelessDisplay link;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService writer = Executors.newSingleThreadExecutor();
    private final int[] origin = new int[2];
    private final android.graphics.Point screen = new android.graphics.Point();
    private Bitmap image, sent, rejected;
    private int hotX, hotY, active, target;
    private float lastX, lastY;
    private boolean pending, visible;
    private LorieView owner;
    private AppPath app;
    private Bitmap failedArrow;

    // The Binder listener replaces one position. No per-event UI or encoder queue.
    private volatile long appPosition = -1;
    void position(int x, int y) {
        appPosition = ((long)x << 32) | (y & 0xffffffffL);
    }

    private static final class AppPath {
        final IInjector service;
        final int window, display, epoch;
        final Bitmap arrow;
        long sent = -1;
        boolean ready;

        AppPath(IInjector service, int window, int display, int epoch, Bitmap arrow) {
            this.service = service;
            this.window = window;
            this.display = display;
            this.epoch = epoch;
            this.arrow = arrow;
        }

        boolean route(boolean enable) {
            try { return service.xdesxCastCursor(window, display, enable); }
            catch (android.os.RemoteException | RuntimeException e) { return false; }
        }
    }

    void followApp(IInjector service, int window, int display, Bitmap arrow, int hotspot, int w, int h) {
        if (writer.isShutdown()) return;
        int epoch = link.cursorEpoch(display);
        if (active != epoch || owner != null || (app != null && (app.window != window
                || app.service != service || app.display != display || app.arrow != arrow))) hide();
        if (pending || epoch == 0 || service == null || window < 0 || arrow == null
                || failedArrow == arrow || w <= 0 || h <= 0) return;
        if (app == null) {
            appPosition = -1;
            app = new AppPath(service, window, display, epoch, arrow);
            active = epoch;
            target = display;
        }
        AppPath path = app;
        long point = appPosition;
        if (path.ready && (point == -1 || point == path.sent)) return;
        boolean first = !path.ready;
        pending = true;
        writer.execute(() -> {
            boolean ok = false;
            try {
                byte[] png = null;
                if (first) {
                    ByteArrayOutputStream out = new ByteArrayOutputStream();
                    if (!arrow.compress(Bitmap.CompressFormat.PNG, 100, out) || out.size() > (1 << 20) - 8) return;
                    png = out.toByteArray();
                    if (link.cursorEpoch(display) != epoch || !path.route(true)) return;
                }
                float x = point == -1 ? .5f : (int)(point >> 32) / (float)w;
                float y = point == -1 ? .5f : (int)point / (float)h;
                ok = link.desktopCursor(display, epoch, png, arrow.getWidth(), arrow.getHeight(),
                        hotspot, 0, x, y, true);
            } finally {
                boolean delivered = ok;
                ui.post(() -> {
                    pending = false;
                    if (app != path) return;
                    if (!delivered) {
                        failedArrow = arrow;
                        hide();
                        Log.i("XdesxWireless", "Android fullscreen cursor using local route");
                        return;
                    }
                    if (first) Log.i("XdesxWireless", "Android fullscreen cursor separated #" + epoch);
                    path.ready = true;
                    path.sent = point;
                });
            }
        });
    }

    CastCursor(WirelessDisplay link) { this.link = link; }

    void shape(Bitmap bitmap, int x, int y) {
        if (bitmap == null && owner != null) hide();
        rejected = null;
        image = bitmap;
        link.cursorImage(bitmap, x, y);
        hotX = x;
        hotY = y;
    }

    private void hide() {
        AppPath previous = app;
        app = null;
        if (previous != null) writer.execute(() -> previous.route(false));
        int old = active, id = target;
        if (old != 0) writer.execute(() -> link.desktopCursor(id, old, null, 0, 0, 0, 0, 0, 0, false));
        release();
    }

    private void release() {
        if (owner != null) owner.setReceiverCursor(false);
        owner = null;
        sent = null;
        active = 0;
    }

    void follow(int display, LorieView view) {
        if (writer.isShutdown()) return;
        int epoch = link.cursorEpoch(display);
        Display d = view == null ? null : view.getDisplay();
        if (app != null || active != epoch || owner != view || d == null || d.getDisplayId() != display || !view.isShown()) {
            if (active != 0) hide();
            if (epoch == 0 || d == null || d.getDisplayId() != display || !view.isShown()) return;
        }
        if (epoch == 0 || pending || image == null || image == rejected) return;
        RectF source = view.getInputSourceRect();
        Rect viewport = view.getInputViewport();
        if (source.isEmpty() || viewport.isEmpty()) return;
        PointF p = view.getRealCursorPosition();
        view.getLocationOnScreen(origin);
        d.getRealSize(screen);
        if (screen.x <= 0 || screen.y <= 0) return;
        float x = (origin[0] + viewport.left + (p.x - source.left) * viewport.width() / source.width()) / screen.x;
        float y = (origin[1] + viewport.top + (p.y - source.top) * viewport.height() / source.height()) / screen.y;
        boolean inside = !view.isFingerCursorHidden() && source.contains(p.x, p.y);
        Bitmap changed = image == sent ? null : image;
        if (changed == null && x == lastX && y == lastY && visible == inside) return;
        active = epoch;
        owner = view;
        target = display;
        int hx = hotX, hy = hotY;
        pending = true;
        writer.execute(() -> {
            boolean ok = false, invalid = false;
            try {
                byte[] png = null;
                if (changed != null) {
                    ByteArrayOutputStream out = new ByteArrayOutputStream();
                    if (!changed.compress(Bitmap.CompressFormat.PNG, 100, out) || out.size() > (1 << 20) - 8) {
                        invalid = true;
                        return;
                    }
                    png = out.toByteArray();
                }
                ok = link.desktopCursor(display, epoch, png, changed == null ? 0 : changed.getWidth(),
                        changed == null ? 0 : changed.getHeight(), hx, hy, x, y, inside);
            } finally {
                boolean delivered = ok, badShape = invalid;
                ui.post(() -> {
                    pending = false;
                    if (active != epoch || owner != view) return;
                    if (!delivered) {
                        if (badShape) rejected = changed;
                        hide();
                        return;
                    }
                    if (sent == null) {
                        view.setReceiverCursor(true);
                        Log.i("XdesxWireless", "desktop cursor separated #" + epoch);
                    }
                    if (changed != null) sent = changed;
                    lastX = x;
                    lastY = y;
                    visible = inside;
                });
            }
        });
    }

    void close() {
        hide();
        writer.shutdown();
    }
}
