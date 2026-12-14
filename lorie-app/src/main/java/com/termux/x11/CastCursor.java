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

    CastCursor(WirelessDisplay link) { this.link = link; }

    void shape(Bitmap bitmap, int x, int y) {
        if (bitmap == null && active != 0) hide();
        rejected = null;
        image = bitmap;
        hotX = x;
        hotY = y;
    }

    private void hide() {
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
        if (active != epoch || owner != view || d == null || d.getDisplayId() != display || !view.isShown()) {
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
        boolean inside = source.contains(p.x, p.y);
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
