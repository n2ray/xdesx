package com.termux.x11;

/** Resizing a window's virtual display without a flash on the phone (AppDisplay.resize). */
final class ResizeStep {
    private ResizeStep() { }

    /**
     * The size to pass through first, or null when none is needed. HyperOS plays a resize with a screenshot of the
     * display, and gives that picture no parent when width and height both grow or neither does: it lands in the default
     * layer stack, the phone's, for some 130 ms (ScreenRotationAnimation). Exactly one of the two grows in each step here.
     */
    static int[] between(int fromWidth, int fromHeight, int width, int height) {
        boolean wider = width > fromWidth, taller = height > fromHeight;
        if (wider != taller || (width == fromWidth && height == fromHeight)) return null;
        return wider ? new int[] {width, fromHeight} : new int[] {width - 1, fromHeight + 1};
    }
}
