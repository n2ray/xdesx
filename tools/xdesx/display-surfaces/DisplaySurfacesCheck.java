package com.termux.x11;

import android.hardware.display.VirtualDisplay;
import android.view.Surface;

// Simulate the outcomes of AppDisplay.resize, including failure during rollback.
final class AppDisplay {
    static boolean rollback, failRestore;
    static void resize(VirtualDisplay d, int width, int height, int dpi, Surface next) {
        Surface old = d.getSurface();
        d.setSurface(next);
        if (rollback) {
            d.fail = failRestore;
            d.setSurface(old);
            throw new IllegalStateException();
        }
    }
}

public final class DisplaySurfacesCheck {
    private static void fails(Runnable operation) {
        try {
            operation.run();
            throw new AssertionError("expected display failure");
        } catch (IllegalStateException | IllegalArgumentException expected) { }
    }

    public static void main(String[] args) {
        Surface first = new Surface();
        VirtualDisplay d = new VirtualDisplay(first);
        DisplaySurfaces.set(d, 1, first);
        assert !first.released;
        for (int i = 0; i < 1000; i++) {
            Surface old = d.getSurface(), next = new Surface();
            DisplaySurfaces.resize(d, 1, 600 + i, 480, 160, next);
            assert old.released && !next.released && d.getSurface() == next;
        }
        Surface last = d.getSurface();
        DisplaySurfaces.set(d, 1, null);
        assert last.released && d.getSurface() == null;
        DisplaySurfaces.resize(d, 1, 400, 480, 160, null);
        Surface restored = new Surface(), rejected = new Surface();
        DisplaySurfaces.set(d, 1, restored);
        d.fail = true;
        fails(() -> DisplaySurfaces.set(d, 1, rejected));
        assert rejected.released && !restored.released;
        d.fail = false;
        AppDisplay.rollback = true;
        Surface rolledBack = new Surface();
        fails(() -> DisplaySurfaces.resize(d, 1, 800, 600, 160, rolledBack));
        assert rolledBack.released && d.getSurface() == restored && !restored.released;
        AppDisplay.failRestore = true;
        Surface retained = new Surface();
        fails(() -> DisplaySurfaces.resize(d, 1, 800, 600, 160, retained));
        assert restored.released && d.getSurface() == retained && !retained.released;
        fails(() -> DisplaySurfaces.close(d));
        assert retained.released && d.closed;
        Surface late = new Surface();
        fails(() -> DisplaySurfaces.set(null, 1, late));
        assert late.released;
        Surface finalSurface = new Surface();
        DisplaySurfaces.close(new VirtualDisplay(finalSurface));
        assert finalSurface.released;
        DisplaySurfaces.close(new VirtualDisplay(null));
        System.out.println("DisplaySurfacesCheck ok");
    }
}
