// Compile-only platform signature. The shell process uses the framework implementation.
package android.app;

public abstract class TaskStackListener implements ITaskStackListener {
    @Override public android.os.IBinder asBinder() { throw new UnsupportedOperationException(); }
    public void onTaskStackChanged() throws android.os.RemoteException {}
    public void onTaskRemoved(int taskId) throws android.os.RemoteException {}
    public void onTaskMovedToFront(ActivityManager.RunningTaskInfo info) throws android.os.RemoteException {}
}
