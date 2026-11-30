package io.github.n2ray.xdesk.input;

/** One position in the displayed Mac picture, independent of its current video resolution. */
public final class SharePointer {
    private double x = .5, y = .5;

    public void move(float dx, float dy, int pictureWidth, int pictureHeight) {
        x = clamp(x + dx / (double)Math.max(1, pictureWidth - 1));
        y = clamp(y + dy / (double)Math.max(1, pictureHeight - 1));
    }

    public void place(float fx, float fy) {
        x = clamp(fx);
        y = clamp(fy);
    }

    public int pixelX(int width) { return (int)Math.round(x * Math.max(0, width - 1)); }
    public int pixelY(int height) { return (int)Math.round(y * Math.max(0, height - 1)); }

    private static double clamp(double v) { return Math.max(0, Math.min(1, v)); }
}
