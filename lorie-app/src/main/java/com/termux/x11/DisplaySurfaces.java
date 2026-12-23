package com.termux.x11;

import android.hardware.display.VirtualDisplay;
import android.view.Surface;

/**
 * Only for the injector's Binder copies of incoming surfaces. The app owns its
 * ImageReader, encoder or SurfaceHolder independently. Caller holds appDisplays.
 */
final class DisplaySurfaces {
    private DisplaySurfaces() {}

    static void set(VirtualDisplay display, int id, Surface next) {
        Surface previous = current(display, id, next);
        try {
            display.setSurface(next);
        } finally {
            releaseDetached(previous, next, display.getSurface());
        }
    }

    static void resize(VirtualDisplay display, int id, int width, int height, int dpi, Surface next) {
        Surface previous = current(display, id, next);
        try {
            AppDisplay.resize(display, width, height, dpi, next);
        } finally {
            // HyperOS can attach next before resizing, then restore previous
            // on failure. Even if rollback throws, keep the actual attachment.
            releaseDetached(previous, next, display.getSurface());
        }
    }

    private static Surface current(VirtualDisplay display, int id, Surface next) {
        if (display != null) return display.getSurface();
        if (next != null) next.release();
        throw new IllegalArgumentException("no display " + id);
    }

    private static void releaseDetached(Surface previous, Surface next, Surface current) {
        if (previous != null && previous != current) previous.release();
        if (next != null && next != previous && next != current) next.release();
    }

    static void close(VirtualDisplay display) {
        Surface last = display.getSurface();
        try {
            display.release();
        } finally {
            if (last != null) last.release();
        }
    }
}
