package com.termux.x11;

import android.graphics.Rect;
import android.os.Build;
import android.view.Surface;
import android.view.SurfaceControl;

/** One instance per cursor layer. Keep its buffer at 1:1 on Android 11 and 12. */
public final class CursorPosition {
    private final Rect source = new Rect();
    private final Rect destination = new Rect();

    public SurfaceControl.Transaction move(SurfaceControl.Transaction t, SurfaceControl layer,
                                           float x, float y, int width, int height) {
        if (Build.VERSION.SDK_INT >= 33) return t.setPosition(layer, x, y);
        source.set(0, 0, Math.max(1, width), Math.max(1, height));
        destination.set(source);
        destination.offset(Math.round(x), Math.round(y));
        return t.setGeometry(layer, source, destination, Surface.ROTATION_0);
    }
}
