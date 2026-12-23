package android.hardware.display;

import android.view.Surface;

public final class VirtualDisplay {
    private Surface surface;
    public boolean fail, closed;

    public VirtualDisplay(Surface initial) { surface = initial; }
    public Surface getSurface() { return surface; }
    public void setSurface(Surface next) {
        if (fail) throw new IllegalStateException();
        if (next != null && next.released) throw new AssertionError("attached released surface");
        surface = next;
    }
    public void release() {
        closed = true;
        surface = null;
        if (fail) throw new IllegalStateException();
    }
}
