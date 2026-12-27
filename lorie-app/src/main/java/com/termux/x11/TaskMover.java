package com.termux.x11;

import android.app.IActivityTaskManager;
import android.os.RemoteException;

import android.content.ComponentName;
import android.util.Log;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * Moves tasks from the external display back to the phone without closing them. Runs in the shell-user process. All of
 * this is hidden API or command output with no promise of stability, so each step has a fallback and failure comes back
 * as text: the phone must still end the session normally.
 */
final class TaskMover {
    private static final String TAG = "XdesxInjector";
    private static final int PHONE_DISPLAY = 0, ACTIVITY_TYPE_STANDARD = 1;
    private static final long AM_TIMEOUT_MS = 5000;

    private TaskMover() { }

    static IActivityTaskManager taskManager() throws ReflectiveOperationException {
        try {
            IActivityTaskManager service = IActivityTaskManager.Stub.asInterface(ShellServices.get("activity_task"));
            if (service == null) throw new IllegalStateException("Activity task service unavailable");
            return service;
        } catch (LinkageError unavailable) {
            throw new IllegalStateException("Activity task service incompatible", unavailable);
        }
    }

    static List<?> allRoots(IActivityTaskManager service) throws RemoteException {
        return android.os.Build.VERSION.SDK_INT >= 31 ? service.getAllRootTaskInfos() : service.getAllStackInfos();
    }

    static List<?> onDisplay(IActivityTaskManager service, int display) throws RemoteException {
        return android.os.Build.VERSION.SDK_INT >= 31
                ? service.getAllRootTaskInfosOnDisplay(display) : service.getAllStackInfosOnDisplay(display);
    }

    static void moveTo(IActivityTaskManager service, int task, int display) throws RemoteException {
        if (android.os.Build.VERSION.SDK_INT >= 31) service.moveRootTaskToDisplay(task, display);
        else service.moveStackToDisplay(task, display);
    }

    /** Skip xdesx's own window and things that are not normal apps, such as a launcher on that display. */
    private static boolean movable(Object info, String ownPackage) {
        try {
            for (String name : new String[]{"baseActivity", "topActivity"}) {
                Field f = info.getClass().getField(name);
                ComponentName c = (ComponentName) f.get(info);
                if (c != null && c.getPackageName().equals(ownPackage)) return false;
            }
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.i(TAG, "task component unknown: " + e);
        }
        try {
            Method m = info.getClass().getMethod("getActivityType");
            return (Integer) m.invoke(info) == ACTIVITY_TYPE_STANDARD;
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.i(TAG, "task type unknown: " + e);
            return true;
        }
    }

    private static List<Integer> listFromSystem(IActivityTaskManager atm, int display, String ownPackage) throws ReflectiveOperationException, RemoteException {
        List<?> infos = onDisplay(atm, display);
        ArrayList<Integer> ids = new ArrayList<>();
        for (Object info : infos) {
            if (movable(info, ownPackage)) ids.add(info.getClass().getField("taskId").getInt(info));
        }
        return ids;
    }

    /**
     * Reads `am stack list`, whose blocks start with `RootTask id=N ... displayId=D` and hold the type and components.
     * Returns the ids in the order listed.
     */
    static List<Integer> parseStackList(String text, int display, String ownPackage) {
        ArrayList<Integer> ids = new ArrayList<>();
        int id = -1;
        boolean wanted = false;
        for (String line : (text + "\nRootTask id=-1 displayId=-1").split("\n")) {
            String t = line.trim();
            if (t.startsWith("RootTask ") || t.startsWith("Stack ")) {
                if (wanted) ids.add(id);
                id = -1;
                wanted = false;
                for (String word : t.split("\\s+")) {
                    if (word.startsWith("id=")) id = parseInt(word.substring(3));
                    else if (word.startsWith("displayId=")) wanted = parseInt(word.substring(10)) == display;
                }
                if (id < 0) wanted = false;
            } else if (t.contains(ownPackage + "/") || t.contains("mActivityType=home") || t.contains("mActivityType=recents") || t.contains("mActivityType=assistant")) {
                wanted = false;
            }
        }
        return ids;
    }

    private static int parseInt(String s) {
        try {
            return Integer.parseInt(s);
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    /** An app as the open platform names it: its package, with "@<user>" for a dual app or one of a work profile. */
    static String packageOf(String app) { return app.indexOf('@') < 0 ? app : app.substring(0, app.indexOf('@')); }
    static int userOf(String app) { return app.indexOf('@') < 0 ? 0 : Integer.parseInt(app.substring(app.indexOf('@') + 1)); }

    /**
     * Removes the app's tasks like swiping them away from recent tasks. Only when that is not available it force stops
     * the app, which is harsher but also closes it.
     */
    /** @param pkg a package, with "@<user>" for only that user's tasks (a dual app or the original beside it) */
    static String closeApp(String pkg) {
        int at = pkg.lastIndexOf('@');
        int user = at < 0 ? -1 : Integer.parseInt(pkg.substring(at + 1));
        if (at >= 0) pkg = pkg.substring(0, at);
        try {
            IActivityTaskManager atm = taskManager();
            List<?> infos = allRoots(atm);
            for (Object info : infos) {
                if (belongsTo(info, pkg) && (user < 0 || info.getClass().getField("userId").getInt(info) == user)) atm.removeTask(info.getClass().getField("taskId").getInt(info));
            }
            return null;
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "removeTask failed, force stopping: " + e);
        }
        String[] r = InjectorService.exec(AM_TIMEOUT_MS, "/system/bin/am", "force-stop", "--user", user < 0 ? "all" : String.valueOf(user), pkg);
        return r[0];
    }

    static List<?> recentTasks(Object atm,int user) throws ReflectiveOperationException {
        Object slice=atm.getClass().getMethod("getRecentTasks",int.class,int.class,int.class)
                .invoke(atm,1000,android.app.ActivityManager.RECENT_WITH_EXCLUDED,user);
        return (List<?>)slice.getClass().getMethod("getList").invoke(slice);
    }

    static boolean hasBasePackage(Object info,String pkg) throws ReflectiveOperationException {
        ComponentName base=(ComponentName)info.getClass().getField("baseActivity").get(info);
        if (base!=null) return pkg.equals(base.getPackageName());
        android.content.Intent intent=(android.content.Intent)info.getClass().getField("baseIntent").get(info);
        return intent!=null && intent.getComponent()!=null && pkg.equals(intent.getComponent().getPackageName());
    }

    static int taskUser(int task,int display) {
        try {
            IActivityTaskManager atm=taskManager();
            for (Object info:onDisplay(atm, display)) {
                if(info.getClass().getField("taskId").getInt(info)==task) return info.getClass().getField("userId").getInt(info);
            }
        } catch(ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) { Log.w(TAG,"identify fullscreen task user",e); }
        return -1;
    }

    /** A private-display task we moved or a verified new HDMI launch. Never remove other tasks of the package. */
    static void closeOwnedTask(int id,int user,String pkg) {
        if (id<0 || user<0 || pkg==null) return;
        try {
            IActivityTaskManager atm=taskManager();
            for(Object info:allRoots(atm)) {
                if(info.getClass().getField("taskId").getInt(info)!=id || info.getClass().getField("userId").getInt(info)!=user) continue;
                if (hasBasePackage(info,pkg)) atm.removeTask(id);
                return;
            }
            // A launcher trampoline may already have finished its last activity, leaving only a recent card.
            for(Object info:recentTasks(atm,user)) {
                if (info.getClass().getField("taskId").getInt(info)==id && info.getClass().getField("userId").getInt(info)==user
                        && hasBasePackage(info,pkg)) {
                    atm.removeTask(id);
                    return;
                }
            }
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) { Log.w(TAG,"close owned task "+id,e); }
    }

    static boolean returnDesktopHost(int target, String pkg, int task) {
        try {
            IActivityTaskManager atm=taskManager();
            for (Object info:onDisplay(atm, PHONE_DISPLAY)) {
                ComponentName base=(ComponentName)info.getClass().getField("baseActivity").get(info);
                if (info.getClass().getField("taskId").getInt(info)==task && base!=null &&
                        pkg.equals(base.getPackageName()) && "com.termux.x11.MainActivity".equals(base.getClassName())) {
                    moveTo(atm, task, target);
                    return true;
                }
            }
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {Log.w(TAG,"reattach X desktop host",e);}
        return false;
    }

    static int moveWindowTask(int source, int target, String pkg, int expected) {
        try {
            IActivityTaskManager atm=taskManager();
            List<?> tasks=onDisplay(atm, source);
            for (Object info:tasks) {
                int id=info.getClass().getField("taskId").getInt(info);
                if ((expected>=0 && expected!=id) || !belongsTo(info,pkg)) continue;
                moveTo(atm, id, target);
                return id;
            }
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG,"move window from "+source+" to "+target,e);
        }
        return -1;
    }

    // Read Android's activity layout, so black pixels inside a video never count as bars.
    static android.graphics.Rect portraitBounds(int display, String pkg, int width, int height) {
        try {
            IActivityTaskManager atm = taskManager();
            List<?> tasks = onDisplay(atm, display);
            for (Object task : tasks) {
                ComponentName top = (ComponentName) task.getClass().getField("topActivity").get(task);
                if (top == null || !pkg.equals(top.getPackageName()) || !visible(task)) continue;
                return PortraitLayout.read(task, width, height);
            }
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError ignored) {
            // Older systems may not expose activity-level bounds.
        }
        return null;
    }

    static boolean belongsTo(Object info, String pkg) throws ReflectiveOperationException {
        for (String name : new String[]{"baseActivity", "topActivity"}) {
            ComponentName c = (ComponentName) info.getClass().getField(name).get(info);
            if (c != null && c.getPackageName().equals(pkg)) return true;
        }
        return false;
    }

    /**
     * What is in front on the display: a package, empty when that is not a normal app (nothing, xdesx's own window or a
     * launcher), or null when this cannot be read. Assumes the system lists tasks top first.
     */
    static String topPackage(int display, String ownPackage) {
        try {
            IActivityTaskManager atm = taskManager();
            List<?> infos = onDisplay(atm, display);
            for (Object info : infos) {
                if (!visible(info)) continue;
                if (!movable(info, ownPackage)) return "";
                ComponentName c = (ComponentName) info.getClass().getField("topActivity").get(info);
                if (c == null) c = (ComponentName) info.getClass().getField("baseActivity").get(info);
                return c != null ? c.getPackageName() : "";
            }
            return "";
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "no top task: " + e);
            return null;
        }
    }

    /** Every normal app with a task on the display (not xdesx, not a launcher); empty when it cannot be read. */
    static List<String> packagesOn(int display, String ownPackage) {
        List<String> out = new java.util.ArrayList<>();
        try {
            IActivityTaskManager atm = taskManager();
            List<?> infos = onDisplay(atm, display);
            for (Object info : infos) {
                if (!movable(info, ownPackage)) continue;
                ComponentName c = (ComponentName) info.getClass().getField("topActivity").get(info);
                if (c == null) c = (ComponentName) info.getClass().getField("baseActivity").get(info);
                if (c != null && !out.contains(c.getPackageName())) out.add(c.getPackageName());
            }
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "no tasks on " + display + ": " + e);
        }
        return out;
    }

    /** The display that has the keyboard, -1 when it cannot be read. */
    static int focusedDisplay() {
        try {
            Object front = taskManager().getFocusedRootTaskInfo();
            return front == null ? -1 : front.getClass().getField("displayId").getInt(front);
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG, "focused display", e);
            return -1;
        }
    }

    /**
     * Gives the keyboard back to the display after a task moved away from it. Android ignores this until the moved
     * activity has resumed, so it is asked until it holds. Android 12 and later only, like the sessions that need it.
     */
    static void refocus(int display) {
        long start = android.os.SystemClock.uptimeMillis();
        try {
            IActivityTaskManager atm = taskManager();
            do {
                atm.focusTopTask(display);
                if (focusedDisplay() == display) return;
                android.os.SystemClock.sleep(2);
            } while (android.os.SystemClock.uptimeMillis() - start < 300);
            Log.w(TAG, "display " + display + " did not get the keyboard back");
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG, "focus display " + display, e);
        }
    }

    /** The user is in something else on the phone, not in xdesx and not on its desktop. */
    static boolean userElsewhere(String ownPackage) {
        try {
            Object front = taskManager().getFocusedRootTaskInfo();
            return front != null && front.getClass().getField("displayId").getInt(front) == PHONE_DISPLAY
                    && !belongsTo(front, ownPackage);
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG, "focused task", e);
            return false;
        }
    }

    static boolean visible(Object info) {
        for (String name : new String[]{"visible", "isVisible"}) {
            try {
                return info.getClass().getField(name).getBoolean(info);
            } catch (ReflectiveOperationException | RuntimeException ignored) { }
        }
        return true;
    }

    /** Returns null when everything on the display went to the phone, otherwise what went wrong. */
    static String moveAllToPhone(int display, String ownPackage) {
        IActivityTaskManager atm = null;
        List<Integer> ids;
        try {
            atm = taskManager();
            ids = listFromSystem(atm, display, ownPackage);
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "no task list from the system, trying am: " + e);
            String[] r = InjectorService.exec(AM_TIMEOUT_MS, "/system/bin/am", "stack", "list");
            if (r[0] != null) return ShellText.code(ShellText.NO_TASK_LIST, r[0]);
            ids = parseStackList(r[1], display, ownPackage);
        }
        // Listed top first. Move the bottom one first, so what was in front stays in front on the phone
        Collections.reverse(ids);
        String error = null;
        for (int id : ids) {
            String e = move(atm, id);
            if (e != null) error = e;
        }
        Log.i(TAG, "moved " + ids + " to the phone: " + (error == null ? "ok" : error));
        return error;
    }

    private static String move(IActivityTaskManager atm, int id) {
        if (atm != null) {
            try {
                moveTo(atm, id, PHONE_DISPLAY);
                return null;
            } catch (RemoteException | RuntimeException | LinkageError e) {
                Log.i(TAG, "moveRootTaskToDisplay failed, trying am: " + e);
            }
        }
        String[] r = InjectorService.exec(AM_TIMEOUT_MS, "/system/bin/am", "display", "move-stack", String.valueOf(id), String.valueOf(PHONE_DISPLAY));
        if (r[0] != null) return r[0];
        return r[1].contains("Error") || r[1].contains("Exception") ? r[1].trim() : null;
    }
}
