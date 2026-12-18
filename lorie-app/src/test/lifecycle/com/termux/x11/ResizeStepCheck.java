package com.termux.x11;

/** No step of a resize may grow both sides or neither: HyperOS then shows the window on the phone for a moment. */
public final class ResizeStepCheck {
    private static void step(int w0, int h0, int w1, int h1) {
        if (w0 == w1 && h0 == h1) return; // nothing to animate
        if ((w1 > w0) == (h1 > h0)) throw new AssertionError(w0 + "x" + h0 + " -> " + w1 + "x" + h1);
    }

    public static void main(String[] args) {
        int[] sizes = {64, 65, 66, 991, 992, 1588, 2560};
        for (int w0 : sizes) for (int h0 : sizes) for (int w1 : sizes) for (int h1 : sizes) {
            int[] b = ResizeStep.between(w0, h0, w1, h1);
            if (b == null) { step(w0, h0, w1, h1); continue; }
            if (b[0] <= 0 || b[1] <= 0) throw new AssertionError("empty");
            step(w0, h0, b[0], b[1]);
            step(b[0], b[1], w1, h1);
        }
        if (ResizeStep.between(800, 600, 800, 600) != null) throw new AssertionError("same size needs no step");
    }
}
