package com.termux.x11;

/** For the checks only: the app's TargetDisplay asks a real DisplayManager. */
public final class TargetDisplay {
    private TargetDisplay() { }

    public static android.view.Display real(android.hardware.display.DisplayManager dm) { return null; }
}
