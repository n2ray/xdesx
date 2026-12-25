// Compile-only platform signature. The shell process uses the framework implementation.
package android.app;

import android.content.Intent;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;
import java.util.List;

public interface IActivityTaskManager extends IInterface {
    void registerTaskStackListener(ITaskStackListener listener) throws RemoteException;
    void unregisterTaskStackListener(ITaskStackListener listener) throws RemoteException;
    int startActivityAsUser(IApplicationThread caller, String pkg, String feature, Intent intent,
            String type, IBinder resultTo, String resultWho, int request, int flags,
            ProfilerInfo profiler, Bundle options, int user) throws RemoteException;
    boolean removeTask(int id) throws RemoteException;
    // Android 12 renamed stacks to root tasks.
    List<?> getAllStackInfos() throws RemoteException;
    List<?> getAllStackInfosOnDisplay(int display) throws RemoteException;
    void moveStackToDisplay(int task, int display) throws RemoteException;
    void focusTopTask(int display) throws RemoteException;
    ActivityTaskManager.RootTaskInfo getFocusedRootTaskInfo() throws RemoteException;
    List<?> getAllRootTaskInfos() throws RemoteException;
    List<?> getAllRootTaskInfosOnDisplay(int display) throws RemoteException;
    void moveRootTaskToDisplay(int task, int display) throws RemoteException;

    abstract class Stub {
        public static IActivityTaskManager asInterface(IBinder binder) { throw new UnsupportedOperationException(); }
    }
}
