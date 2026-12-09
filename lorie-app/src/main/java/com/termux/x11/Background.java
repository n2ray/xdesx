package com.termux.x11;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.PowerManager;
import android.provider.Settings;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.nio.charset.StandardCharsets;

/**
 * What Android is allowed to do to a running desktop, and how the app gets what it needs — in one place, because these
 * are the only two settings that decide whether an hour in the background ends in a desktop or in a lost session
 * (survey 8.4, risks 1 and 5).
 *
 * <p><b>Battery restrictions.</b> Without an exemption, a phone in Doze cuts network and jobs; the desktop survives
 * (a foreground service is exempt from the ordinary background limits) but its download and its updates stop. One
 * exemption, asked for here, one screen.
 *
 * <p><b>Android's child-process limit</b> ("phantom process killer", Android 12+). An app's own children are not
 * processes Android knows: it kills them when the device has more than
 * {@code activity_manager max_phantom_processes} of them at once — 32 by default, for all apps together — and also
 * trims any process of an app in the background that uses too much CPU. A desktop of a browser has far more than 32.
 * The exemption exists in two forms, and which one works depends on the ROM:
 * <ul>
 *   <li>AOSP 12L+: the setting {@code settings_enable_monitor_phantom_procs=0} (the Developer options switch
 *       "Disable child process restrictions" writes it).</li>
 *   <li>HyperOS / MIUI / ColorOS / MagicOS / OriginOS: that setting is ignored or unwritable and is often {@code null};
 *       the limit is {@code device_config activity_manager max_phantom_processes}, which only the shell user may
 *       write. Raised, it leaves {@code settings_enable_monitor_phantom_procs} untouched — the 1.0 bar asks for
 *       exactly that.</li>
 * </ul>
 * Both are applied from here: the settings key through the app's own WRITE_SECURE_SETTINGS (granted by the shell server
 * in ShellServer), the limit through the shell server itself ({@link ShellActivation#execAsShell}), and the result is
 * <em>read back</em> rather than assumed.
 */
final class Background {
    private static final String TAG = "XDeskBackground";
    /** ActivityManagerConstants' own feature flag name, backed by a global setting on AOSP. */
    static final String PHANTOM_SETTING = "settings_enable_monitor_phantom_procs";
    /** ActivityManagerConstants.DEFAULT_MAX_PHANTOM_PROCESSES. */
    static final int DEFAULT_PHANTOM_LIMIT = 32;
    /** What counts as "raised": any real phone's phantom count stays far below it. */
    private static final int RAISED = 100000;
    private static final int HUGE = 2147483647;

    enum State { ON, OFF, UNKNOWN }

    private Background() { }

    // ---- Battery ----

    /** True while Doze and the app-standby limits leave this app's background work alone. */
    static boolean batteryExempt(Context c) {
        PowerManager pm = c.getSystemService(PowerManager.class);
        return pm != null && pm.isIgnoringBatteryOptimizations(c.getPackageName());
    }

    static State battery(Context c) {
        return batteryExempt(c) ? State.ON : State.OFF;
    }

    /**
     * Asks for the exemption (one system dialog), or opens the list where it is switched on: the direct request is
     * only honoured for apps that declare REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, and some ROMs ignore it entirely.
     */
    static void requestBatteryExemption(Activity a) {
        try {
            a.startActivity(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                    Uri.parse("package:" + a.getPackageName())));
        } catch (RuntimeException e) {
            Log.w(TAG, "battery exemption request", e);
            try {
                a.startActivity(new Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS));
            } catch (RuntimeException again) {
                Log.w(TAG, "battery exemption list", again);
            }
        }
    }

    static boolean canRequestBatteryExemption(Context c) {
        return c.getPackageManager().checkPermission("android.permission.REQUEST_IGNORE_BATTERY_OPTIMIZATIONS",
                c.getPackageName()) == PackageManager.PERMISSION_GRANTED;
    }

    // ---- Android's child-process limit ----

    /** ON: Android will not trim this app's child processes. OFF: it will (more than the limit). UNKNOWN: unreadable. */
    static State childProcesses(Context c) {
        Integer flag = globalInt(c, PHANTOM_SETTING);
        if (flag != null && flag == 0) return State.ON;          // monitoring off (AOSP)
        int limit = phantomLimit();
        if (limit > 0) return limit >= RAISED ? State.ON : State.OFF;
        if (flag != null) return State.OFF;                      // monitoring on, limit unknown: the limit governs
        return State.UNKNOWN;                                    // no key and no limit to read: not this app's ROM
    }

    /**
     * ActivityManagerConstants.MAX_PHANTOM_PROCESSES as the system enforces it, or -1 when it has not been read yet.
     * Non-blocking by design (the page and the status line call it); {@link #readPhantomLimit} fills it in from the
     * shell, which is the only way to read {@code device_config} — and the only knob HyperOS honours.
     */
    static int phantomLimit() {
        return limit >= 0 ? limit : -1;
    }

    /** -1 = never read; 0 = read and unreadable; else the limit. */
    private static volatile int limit = -1;

    /** Reads the enforced limit through the shell server (device_config). Blocking: off the main thread. */
    static int readPhantomLimit(Context c) {
        String out = ShellActivation.get(c).execAsShell(
                "/system/bin/device_config get activity_manager max_phantom_processes");
        if (out == null) return limit;
        Integer v = null;
        try {
            v = Integer.parseInt(out.trim());
        } catch (RuntimeException notANumber) {
            if (out.trim().equals("null")) v = 0;               // the ROM has no such config: AOSP's 32 applies
        }
        limit = v != null ? v : 0;
        Log.i(TAG, "max_phantom_processes=" + (v != null ? String.valueOf(v) : "?") + " (" + out.trim() + ")");
        return limit;
    }

    /**
     * Applies the exemption and reads it back. @return the state after, with {@code detail} for the log: which form was
     * applied, or why none could be.
     *
     * <p>Order matters on the phones this ships to: the device_config limit first (HyperOS — and it leaves the named
     * setting untouched), the global setting second (AOSP). Never both silently: the log says which one took.
     *
     * <p>Deliberately no {@code device_config set_sync_disabled_for_tests persistent}: that would freeze every
     * DeviceConfig namespace on the user's phone, not only this one. The limit is therefore raised again whenever a
     * phone's value is below what a desktop needs ({@link #ensureExemptions}), which the app reads at every start.
     */
    static State applyChildProcessExemption(Context c, StringBuilder detail) {
        State before = childProcesses(c);
        boolean wroteLimit = raiseLimit(c), wroteFlag = false;
        // The limit is what the system enforces next: read it back rather than trust the write
        readPhantomLimit(c);
        if (detail != null) detail.append("device_config max_phantom_processes=")
                .append(wroteLimit ? phantomLimit() : "unreachable").append(' ');
        // AOSP's switch, and the only thing some ROMs honour. Written only when the limit path is not available or did
        // not make the exemption visible: on HyperOS this key is not read at all, so it stays as the ROM left it.
        if (childProcesses(c) != State.ON) {
            Integer flag = globalInt(c, PHANTOM_SETTING);
            if (flag != null) {
                try {
                    Settings.Global.putInt(c.getContentResolver(), PHANTOM_SETTING, 0);
                    wroteFlag = true;
                    if (detail != null) detail.append(PHANTOM_SETTING + "=0 ");
                } catch (RuntimeException denied) {
                    if (detail != null) detail.append(PHANTOM_SETTING + " not writable (").append(denied.getClass().getSimpleName()).append(") ");
                }
            }
        }
        State after = childProcesses(c);
        Log.i(TAG, "child-process exemption: " + before + " -> " + after
                + (wroteLimit ? " via device_config" : "") + (wroteFlag ? " via " + PHANTOM_SETTING : ""));
        if (detail != null) detail.append("-> ").append(after);
        return after;
    }

    /** The Developer options screen that holds AOSP's switch, for the ROMs where the app cannot do it itself. */
    static Intent developerOptions() {
        return new Intent(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS);
    }

    /**
     * Puts the child-process limit back where a desktop needs it — a reboot, a remote config or an OEM cleaner can take
     * it away. Called at every app start and after every desktop start, off the main thread: one shell read when the
     * phone is already above it, and the write (with one line: before -> after) only when the value is below it.
     */
    static void ensureExemptions(Context c) {
        int before = readPhantomLimit(c);
        // Below 0: no shell to ask with, so nothing can be written either. RAISED is what a desktop needs.
        if (before < 0 || before >= RAISED) return;
        raiseLimit(c);
        Log.i(TAG, "child-process limit: " + before + " -> " + readPhantomLimit(c));
    }

    /**
     * {@code device_config put activity_manager max_phantom_processes}, which only the shell user may do. False when no
     * shell server answered: the caller then has the global setting or the Developer options screen.
     */
    private static boolean raiseLimit(Context c) {
        return ShellActivation.get(c).execAsShell(
                "/system/bin/device_config put activity_manager max_phantom_processes " + HUGE) != null;
    }

    /** The exact line a page or a log shows: what is missing, in the phone's own terms. */
    static String describe(Context c) {
        State p = childProcesses(c);
        int limit = phantomLimit();
        boolean battery = batteryExempt(c);
        StringBuilder sb = new StringBuilder();
        sb.append("battery ").append(battery ? "unrestricted" : "restricted");
        sb.append(", child processes ").append(p == State.ON ? "protected" : p == State.OFF ? "not protected" : "state unknown");
        if (limit > 0) sb.append(" (limit ").append(limit).append(')');
        sb.append(", ").append(processes(c)).append(" processes");
        return sb.toString();
    }

    // ---- What this session costs, as the check scripts see it ----

    /** Processes of this app's uid other than the app process itself: exactly what Android counts as children. */
    static int processes(Context c) {
        return (int) load(c)[0];
    }

    /** Process count and RSS of this app's uid, as Android's own accounting sees it. */
    static long[] load(Context c) {
        long pages = 0;
        int count = 0;
        int myUid = android.os.Process.myUid(), me = android.os.Process.myPid();
        File[] procs = new File("/proc").listFiles();
        if (procs == null) return new long[]{0, 0};
        for (File p : procs) {
            int pid;
            try { pid = Integer.parseInt(p.getName()); } catch (NumberFormatException e) { continue; }
            if (pid == me) continue;
            try {
                if (Os.stat(p.getPath()).st_uid != myUid) continue;
                String statm = new String(java.nio.file.Files.readAllBytes(new File(p, "statm").toPath()),
                        StandardCharsets.US_ASCII).trim();
                pages += Long.parseLong(statm.split(" ")[1]);
                count++;
            } catch (ErrnoException | java.io.IOException | RuntimeException gone) { /* ended meanwhile */ }
        }
        return new long[]{count, pages * 4096L / (1024 * 1024)};
    }

    // ---- CPU clocks: the phone's own governor, and whether it is holding the desktop back ----

    /**
     * "full" when every present CPU may reach its own maximum, else the capped groups as
     * {@code cpu7 2611/4320;cpu0 1785/1785}. HyperOS caps the prime cores to about 70% unless Game Turbo counts the app
     * as a game (survey 8.2); nothing in the app read this before, so the user could not tell a slow desktop from a
     * capped one.
     */
    static String cpuCaps() {
        long[] max = new long[16], top = new long[16];
        int[] id = new int[16];
        int n = 0;
        for (int cpu = 0; cpu < 16; cpu++) {
            long m = readLong("/sys/devices/system/cpu/cpu" + cpu + "/cpufreq/scaling_max_freq");
            long t = readLong("/sys/devices/system/cpu/cpu" + cpu + "/cpufreq/cpuinfo_max_freq");
            if (m <= 0 || t <= 0) continue;
            id[n] = cpu; max[n] = m; top[n] = t; n++;
        }
        if (n == 0) return "unknown";
        // One entry per cluster: cpu0-5 2745/3532;cpu6-7 3072/4320 — how the user reads it, not per core
        StringBuilder capped = new StringBuilder();
        for (int i = 0; i < n; ) {
            int j = i;
            while (j + 1 < n && id[j + 1] == id[j] + 1 && max[j + 1] == max[i] && top[j + 1] == top[i]) j++;
            if (top[i] > max[i]) {
                if (capped.length() > 0) capped.append(';');
                capped.append("cpu").append(id[i]);
                if (id[j] != id[i]) capped.append('-').append(id[j]);
                capped.append(' ').append(max[i] / 1000).append('/').append(top[i] / 1000);
            }
            i = j + 1;
        }
        if (capped.length() == 0) return "full cpu" + id[0] + " " + max[0] / 1000 + '/' + top[0] / 1000;
        return "capped " + capped;
    }

    static boolean cpuCapped() {
        return cpuCaps().startsWith("capped");
    }

    // ---- helpers ----

    private static Integer globalInt(Context c, String key) {
        try {
            String v = Settings.Global.getString(c.getContentResolver(), key);
            if (v == null) return null;           // the key does not exist on this ROM
            return Integer.parseInt(v.trim());
        } catch (RuntimeException e) {
            return null;
        }
    }

    private static long readLong(String path) {
        try {
            String s = new String(java.nio.file.Files.readAllBytes(new File(path).toPath()),
                    StandardCharsets.US_ASCII).trim();
            return Long.parseLong(s);
        } catch (java.io.IOException | RuntimeException e) {
            return -1;
        }
    }
}
