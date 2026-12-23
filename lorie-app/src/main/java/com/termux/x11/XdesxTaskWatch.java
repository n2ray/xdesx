package com.termux.x11;

import android.app.IActivityTaskManager;
import android.app.TaskStackListener;

import android.os.*;
import android.util.Log;
import java.util.HashMap;
import java.util.List;

/** The shell observes actual task removals. Idle windows need no polling. */
final class XdesxTaskWatch {
    private final XdesxWindowRecents recents;
    XdesxTaskWatch(XdesxWindowRecents recents) { this.recents=recents; }
    private final HashMap<Integer,IXdesxWindowListener> windows=new HashMap<>();
    private final Handler handler=new Handler(Looper.getMainLooper());
    private int nativeWindow = -1, nativeDisplay = -1, nativeTask = -1;

    private volatile HdmiLaunch direct;
    private long emptySince;
    synchronized void fullscreen(int window, int external, int task,HdmiLaunch launch) {
        direct=launch;
        emptySince=0;
        nativeWindow = external >= 0 ? window : -1;
        nativeDisplay = external;
        nativeTask = task;
    }

    private volatile Runnable gameFrontChanged;
    void gameFrontChanged(Runnable callback) {
        gameFrontChanged = callback;
    }

    private IActivityTaskManager atm;
    private TaskStackListener listener;
    private final Runnable check=this::checkEmpty;

    private final KeyRoute.EditorPress editorPress = new KeyRoute.EditorPress();
    private final Runnable checkEditor = this::checkEditor;

    void editorPressed(int display) {
        editorPress.press(display, SystemClock.uptimeMillis());
    }

    // Only after a press AND a task transition. Allow ordinary automatic shows
    // to settle first. Never poll, inspect editor contents or replay the tap.
    private void checkEditor() {
        IActivityTaskManager tasks;
        synchronized (this) { tasks = atm; }
        if (tasks == null) return;
        try {
            android.app.ActivityTaskManager.RootTaskInfo top = tasks.getFocusedRootTaskInfo();
            if (top == null || top.displayId <= 0) return;
            long press = editorPress.take(top.displayId, SystemClock.uptimeMillis());
            if (press < 0 || (top.requestedVisibleTypes & android.view.WindowInsets.Type.ime()) == 0) return;
            IXdesxWindowListener callback;
            synchronized (this) { callback = windows.get(top.displayId); }
            if (callback != null) callback.editorRequested(top.displayId, press);
        } catch (RemoteException | RuntimeException | LinkageError ignored) {
            // ROM without this task metadata: leave the normal IME and toolbar unchanged.
        }
    }

    synchronized void add(int display,IXdesxWindowListener callback) {
        windows.put(display,callback);
        if (display==nativeWindow && direct!=null) handler.post(check);
        if (listener!=null) return;
        try {
            atm=TaskMover.taskManager();
            // Let the platform decode its own task events. A system update can change
            // transaction numbers and the parcel layout without changing these callbacks.
            TaskStackListener next = new TaskStackListener() {
                @Override public void onTaskStackChanged() {
                    if (Build.VERSION.SDK_INT >= 37 && editorPress.schedule(SystemClock.uptimeMillis())) {
                        handler.removeCallbacks(checkEditor);
                        handler.postDelayed(checkEditor, KeyRoute.EditorPress.SETTLE_MS);
                    }
                }

                @Override public void onTaskMovedToFront(android.app.ActivityManager.RunningTaskInfo info) {
                    if (info != null) recents.observe(info);
                    Runnable checkGame = gameFrontChanged;
                    if (checkGame != null) handler.post(checkGame);
                    HdmiLaunch launch = direct;
                    if (launch != null && info != null && info.topActivity != null
                            && launch.pkg.equals(info.topActivity.getPackageName())) {
                        handler.post(() -> { if (direct == launch) launch.activeTask(); });
                    }
                }

                @Override public void onTaskRemoved(int taskId) {
                    handler.removeCallbacks(check);
                    handler.postDelayed(check, 200);
                }
            };
            atm.registerTaskStackListener(next);
            listener = next;
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.w("XDesX", "cannot watch task removal", e);
        }
    }

    private synchronized void checkEmpty() {
        if (listener==null) return;
        for (int display:windows.keySet()) try {
            // Display removal and task-removal callbacks can arrive in either order.
            if (display==nativeWindow && DensityOverride.uniqueId(nativeDisplay)==null) continue;
            List<?> tasks=TaskMover.onDisplay(atm, display == nativeWindow ? nativeDisplay : display);
            if (display == nativeWindow) {
                boolean present = false;
                for (Object info : tasks) {
                    if (info.getClass().getField("taskId").getInt(info) == nativeTask) present = true;
                }
                if (direct!=null) {
                    present=direct.activeTask()>=0;
                    if (present) emptySince=0;
                    else if (emptySince==0) {
                        emptySince=SystemClock.elapsedRealtime();
                        handler.postDelayed(check,650);
                        continue;
                    }
                }
                if (!present) windows.get(display).taskEnded(nativeTask);
            } else if (tasks.isEmpty()) windows.get(display).taskEnded(-1);
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) { Log.w("XDesX","check window tasks",e); }
    }
    synchronized void remove(int display) {
        if (nativeWindow == display) fullscreen(-1, -1, -1,null);
        windows.remove(display);
        if (windows.isEmpty()) clear();
    }
    synchronized void clear() {
        fullscreen(-1,-1,-1,null);
        windows.clear();
        editorPressed(-1);
        handler.removeCallbacks(checkEditor);
        handler.removeCallbacks(check);
        if (listener==null) return;
        try { atm.unregisterTaskStackListener(listener); }
        catch (RemoteException | RuntimeException | LinkageError e) { Log.w("XDesX","unregister task listener",e); }
        listener=null;
    }
}
