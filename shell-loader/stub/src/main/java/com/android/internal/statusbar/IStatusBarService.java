package com.android.internal.statusbar;

import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

/** Compile-only platform interface. The shell uses the system's Binder implementation. */
public interface IStatusBarService extends IInterface {
    void hideCurrentInputMethodForBubbles(int displayId) throws RemoteException;

    abstract class Stub {
        public static IStatusBarService asInterface(IBinder binder) { throw new UnsupportedOperationException(); }
    }
}
