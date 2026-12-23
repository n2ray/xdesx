package android.view;

// A Binder copy has an independent lifetime even when its producer is shared.
public final class Surface {
    public boolean released;
    public void release() {
        if (released) throw new AssertionError("double release");
        released = true;
    }
}
