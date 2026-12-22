package com.termux.x11;

import android.view.IWindowManager;

import android.util.Log;
import android.view.Display;
import java.util.ArrayList;
import java.util.HashSet;

/**
 * Forces the interface size of the external display, what `wm density N -d ID` does. Runs in the shell-user process.
 * Hidden API first, `wm` when that fails, and failure comes back as text. The system keeps a forced density across
 * reboots, keyed by the physical display, so everything set here is cleared again when the session ends.
 */
final class DensityOverride {
    private static final String TAG = "XdesxInjector";
    /** UserHandle.USER_CURRENT, what `wm density` uses. */
    private static final int USER_CURRENT = -2;
    private static final long WM_TIMEOUT_MS = 5000;

    private final HashSet<Integer> ours = new HashSet<>();

    static IWindowManager windowManager() throws ReflectiveOperationException {
        try {
            IWindowManager service = IWindowManager.Stub.asInterface(ShellServices.get("window"));
            if (service == null) throw new IllegalStateException("Window service unavailable");
            return service;
        } catch (LinkageError unavailable) {
            throw new IllegalStateException("Window service incompatible", unavailable);
        }
    }

    private static String runWm(String... args) {
        String[] argv = new String[args.length + 2];
        argv[0] = "/system/bin/wm";
        argv[1] = "density";
        System.arraycopy(args, 0, argv, 2, args.length);
        String[] r = InjectorService.exec(WM_TIMEOUT_MS, argv);
        if (r[0] != null) return r[0];
        return r[1].contains("Error") || r[1].contains("Exception") ? r[1].trim() : null;
    }

    /** Returns null, or what went wrong. Never touches the phone's own screen. */
    synchronized String set(int display, int dpi) {
        if (display == Display.DEFAULT_DISPLAY) return ShellText.code(ShellText.PHONE_SCREEN);
        String error = write(display,dpi);
        if (error == null) ours.add(display);
        return error;
    }

    private static String write(int display, int dpi) {
        String error = null;
        try {
            IWindowManager wm = windowManager();
            wm.setForcedDisplayDensityForUser(display, dpi, USER_CURRENT);
        } catch (ReflectiveOperationException | android.os.RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "setForcedDisplayDensityForUser failed, trying wm: " + e);
            error = runWm(String.valueOf(dpi), "-d", String.valueOf(display));
        }
        return error;
    }

    // Compare before writing: another display or an intervening user change must win.
    static int scoped(int display,String unique,int expected,int target) {
        if (display<=0 || unique==null || !unique.equals(uniqueId(display))) return -1;
        try {
            IWindowManager wm=windowManager();
            int current=wm.getBaseDisplayDensity(display);
            if (target<0 || current!=expected) return current;
            if (target==0) {
                String err=runWm("reset","-d",String.valueOf(display));
                if (err!=null) return -1;
                keepOwnDensity(display);
            } else if (write(display,target)!=null) return -1;
            return wm.getBaseDisplayDensity(display);
        } catch (ReflectiveOperationException | android.os.RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG,"HDMI fullscreen density",e);
            return -1;
        }
    }

    /** Returns null, or what went wrong. @param force also when this process did not set it */
    synchronized String clear(int display, boolean force) {
        if (display == Display.DEFAULT_DISPLAY) return null;
        if (!ours.remove(display) && !force) return null;
        String error = null;
        try {
            IWindowManager wm = windowManager();
            wm.clearForcedDisplayDensityForUser(display, USER_CURRENT);
        } catch (ReflectiveOperationException | android.os.RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "clearForcedDisplayDensityForUser failed, trying wm: " + e);
            error = runWm("reset", "-d", String.valueOf(display));
        }
        if (error == null) keepOwnDensity(display);
        return error;
    }

    /**
     * HyperOS gives a cleared external display the phone's density (persist.miui.density_v2, 600 on the 15 Ultra)
     * instead of its own, so everything on it is huge. Then force its own density, which is what clearing means.
     */
    private static void keepOwnDensity(int display) {
        int own = defaultDensity(display);
        if (own <= 0) return;
        int now;
        try {
            IWindowManager wm = windowManager();
            now = wm.getBaseDisplayDensity(display);
        } catch (ReflectiveOperationException | android.os.RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "getBaseDisplayDensity failed: " + e);
            return;
        }
        if (now <= 0 || now == own) return;
        Log.i(TAG, "display " + display + " fell back to density " + now + " after clearing, setting its own " + own);
        try {
            IWindowManager wm = windowManager();
            wm.setForcedDisplayDensityForUser(display, own, USER_CURRENT);
        } catch (ReflectiveOperationException | android.os.RemoteException | RuntimeException | LinkageError e) {
            String error = runWm(String.valueOf(own), "-d", String.valueOf(display));
            if (error != null) Log.w(TAG, "cannot restore density on display " + display + ": " + error);
        }
    }

    /** Everything this process set, when the session ends. */
    synchronized void clearOurs() {
        for (int display : new ArrayList<>(ours)) {
            String error = clear(display, false);
            if (error != null) Log.w(TAG, "density not cleared on display " + display + ": " + error);
        }
    }

    /** The display's own density, or 0 when unknown. */
    static int defaultDensity(int display) {
        try {
            IWindowManager wm = windowManager();
            return wm.getInitialDisplayDensity(display);
        } catch (ReflectiveOperationException | android.os.RemoteException | RuntimeException | LinkageError e) {
            Log.i(TAG, "getInitialDisplayDensity failed, trying wm: " + e);
        }
        String[] r = InjectorService.exec(WM_TIMEOUT_MS, "/system/bin/wm", "density", "-d", String.valueOf(display));
        return r[0] == null ? parsePhysical(r[1]) : 0;
    }

    /** Reads "Physical density: 213" from `wm density`. */
    static int parsePhysical(String wmOutput) {
        for (String line : wmOutput.split("\n")) {
            if (!line.startsWith("Physical density:")) continue;
            try {
                return Integer.parseInt(line.substring(line.indexOf(':') + 1).trim());
            } catch (NumberFormatException e) {
                return 0;
            }
        }
        return 0;
    }

    /** Stays the same for one physical display across replugging, unlike the display id. Null when unknown. */
    static String uniqueId(int display) {
        try {
            Display target = AppDisplay.shellContext().getSystemService(android.hardware.display.DisplayManager.class)
                    .getDisplay(display);
            // Same non-SDK identifier used for keyboard routing. Never reuse an ID on unplug.
            return target == null || !target.isValid() ? null : (String) Display.class.getMethod("getUniqueId").invoke(target);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            Log.i(TAG, "no unique id for the display: " + e);
            return null;
        }
    }
}
