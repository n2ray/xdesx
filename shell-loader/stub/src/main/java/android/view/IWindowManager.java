package android.view;

import android.graphics.Point;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

/** Compile-only subset of the platform window service, Android 11–17. Never packaged in the app. */
public interface IWindowManager extends IInterface {
    void getInitialDisplaySize(int display, Point size) throws RemoteException;
    void getBaseDisplaySize(int display, Point size) throws RemoteException;
    void setForcedDisplaySize(int display, int width, int height) throws RemoteException;
    void clearForcedDisplaySize(int display) throws RemoteException;
    int getInitialDisplayDensity(int display) throws RemoteException;
    int getBaseDisplayDensity(int display) throws RemoteException;
    void setForcedDisplayDensityForUser(int display, int density, int user) throws RemoteException;
    void clearForcedDisplayDensityForUser(int display, int user) throws RemoteException;

    abstract class Stub {
        public static IWindowManager asInterface(IBinder binder) { throw new UnsupportedOperationException(); }
    }
}
