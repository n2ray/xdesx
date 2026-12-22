package android.os;

/** Compile-only platform signature. Used only by the shell process. */
public final class ServiceManager {
    public static IBinder getService(String name) { throw new UnsupportedOperationException(); }
}
