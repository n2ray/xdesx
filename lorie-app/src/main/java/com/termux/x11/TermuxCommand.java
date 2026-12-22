package com.termux.x11;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.util.SparseArray;
import android.widget.Toast;
import com.termux.x11.app.R;

/** 让 Termux 运行命令并把输出传回来。和 DesktopSession.run 一样要 RUN_COMMAND 权限和 allow-external-apps。 */
final class TermuxCommand {
    interface Callback {
        void onOutput(String stdout);
        /** Termux 没运行命令，或者命令出错了：要告诉用户的话。 */
        void onFailure(String message);
    }

    private static final String TAG = "xdesx";
    /** Use the installed package's directory for this Android user/profile. */
    static String bashPath(Context c) {
        try {
            String dir = c.getPackageManager().getApplicationInfo("com.termux", 0).dataDir;
            return dir == null ? null : new java.io.File(dir, "files/usr/bin/bash").getPath();
        } catch (android.content.pm.PackageManager.NameNotFoundException | SecurityException unavailable) {
            return null;
        }
    }

    static final String EXTRA_ID = "xdesk_command_id";
    /** Termux 结果里的键，见 termux-shared 的 PluginResultsService。err 不是 RESULT_OK 时命令没有运行。 */
    private static final String EXTRA_RESULT = "result", RESULT_STDOUT = "stdout", RESULT_STDERR = "stderr",
        RESULT_EXIT = "exitCode", RESULT_ERR = "err", RESULT_ERRMSG = "errmsg";
    /** bash 找不到命令。 */
    private static final int EXIT_NOT_FOUND = 127;
    private static final String INSTALL_SCRIPT = "curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/xdesk/install.sh";
    private static final String INSTALL = INSTALL_SCRIPT + " | bash";

    /**
     * The install line for this app: always its own version (CLI.md §1), so a beta app never gets the newest stable
     * command and a stable one never a beta; a build without a release version gets the default (the newest stable).
     * The assignment goes on the bash side of the pipe: in front of curl it would not reach the install script.
     */
    static String installLine(String version) {
        if (version == null) {
            String v = BuildConfig.VERSION_NAME;
            if (v != null && !v.isEmpty() && Character.isDigit(v.charAt(0)) && !v.contains("dev")) version = "v" + v;
        }
        return version == null ? INSTALL : INSTALL_SCRIPT + " | XDESK_VERSION=" + version + " bash";
    }

    private static final SparseArray<Callback> PENDING = new SparseArray<>();
    /** A command that never answers would keep its callback, and the Activity it captures, for ever. */
    private static final long REPLY_TIMEOUT_MS = 300_000;
    private static int nextId = 1;

    private TermuxCommand() { }

    /**
     * xdesx cannot install xdesx itself: a fresh Termux runs no commands from other apps until allow-external-apps is
     * set in it, which the install line does. So the line goes to the clipboard and Termux opens, to paste it there.
     */
    static void copyInstallAndOpen(Context c) {
        copyInstallAndOpen(c, null);
    }

    /**
     * @param version a tag such as "v0.6.0-beta.5" (CLI.md §1): install.sh installs that release instead of the newest.
     *     It goes on the bash side of the pipe; a leading assignment would only reach curl, not the install script.
     */
    static void copyInstallAndOpen(Context c, String version) {
        String line = installLine(version);
        ClipboardManager cm = c.getSystemService(ClipboardManager.class);
        if (cm != null) cm.setPrimaryClip(ClipData.newPlainText("xdesx", line));
        Toast.makeText(c, R.string.xd_termux_install_copied, Toast.LENGTH_LONG).show();
        Intent open = c.getPackageManager().getLaunchIntentForPackage("com.termux");
        if (open == null) return;
        try {
            c.startActivity(open.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (RuntimeException e) {
            Log.w(TAG, "Opening Termux", e);
        }
    }

    /**
     * A session's start script (~/.config/xdesk/sessions/NAME.sh, CLI.md §5) in an editor, in a Termux terminal the
     * user sees: $EDITOR when the shell has one, else nano, else vi. The name is checked before it goes into the
     * command; a file that does not exist is not created (xdesk setup writes it).
     */
    static boolean editSession(Context c, String name) {
        String bash = bashPath(c);
        if (bash == null) return false;
        if (name == null || !name.matches("[A-Za-z0-9._+-]+")) return false;
        String f = "$HOME/.config/xdesk/sessions/" + name + ".sh";
        String script = "f=" + f + "; if [ ! -e \"$f\" ]; then echo \"No $f: run xdesk setup first\"; read -r _; exit 1; fi; "
                + "e=${EDITOR:-}; if [ -z \"$e\" ]; then if command -v nano >/dev/null; then e=nano; else e=vi; fi; fi; "
                + "exec $e \"$f\"";
        Intent i = new Intent("com.termux.RUN_COMMAND");
        i.setClassName("com.termux", "com.termux.app.RunCommandService");
        i.putExtra("com.termux.RUN_COMMAND_PATH", bash);
        i.putExtra("com.termux.RUN_COMMAND_ARGUMENTS", new String[]{"-c", script});
        i.putExtra("com.termux.RUN_COMMAND_BACKGROUND", false);
        // 0: a new terminal session, shown in Termux's window
        i.putExtra("com.termux.RUN_COMMAND_SESSION_ACTION", "0");
        try {
            c.startForegroundService(i);
        } catch (RuntimeException e) {
            Log.w(TAG, "RUN_COMMAND (edit) failed", e);
            return false;
        }
        // Termux brings its window up from the service only with its own overlay permission: xdesx is in front and may
        Intent open = c.getPackageManager().getLaunchIntentForPackage("com.termux");
        if (open != null) {
            try {
                c.startActivity(open.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (RuntimeException e) {
                Log.w(TAG, "Opening Termux", e);
            }
        }
        return true;
    }

    /** 在 bash -c 里运行。结果回到主线程；Termux 不理就没有回调，调用方自己算超时。 */
    static boolean run(Context c, String script, Callback callback) {
        String bash = bashPath(c);
        if (bash == null) return false;
        final int id;
        synchronized (PENDING) {
            id = nextId++;
            PENDING.put(id, callback);
        }
        // Its own copy, so a late answer is dropped like a missing one rather than acting on an old screen
        final Handler expiry = new Handler(Looper.getMainLooper());
        final Runnable drop = () -> {
            synchronized (PENDING) {
                if (PENDING.get(id) == callback) PENDING.remove(id);
            }
        };
        expiry.postDelayed(drop, REPLY_TIMEOUT_MS);
        // Termux 要往里填结果，所以必须可变；用显式 Intent 才允许可变
        Intent result = new Intent(c, TermuxResultReceiver.class).putExtra(EXTRA_ID, id);
        PendingIntent pending = PendingIntent.getBroadcast(c, id, result, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_MUTABLE);
        Intent i = new Intent("com.termux.RUN_COMMAND");
        i.setClassName("com.termux", "com.termux.app.RunCommandService");
        i.putExtra("com.termux.RUN_COMMAND_PATH", bash);
        i.putExtra("com.termux.RUN_COMMAND_ARGUMENTS", new String[]{"-c", script});
        i.putExtra("com.termux.RUN_COMMAND_BACKGROUND", true);
        i.putExtra("com.termux.RUN_COMMAND_PENDING_INTENT", pending);
        try {
            c.startForegroundService(i);
            return true;
        } catch (RuntimeException e) {
            Log.w(TAG, "RUN_COMMAND failed", e);
            expiry.removeCallbacks(drop);
            synchronized (PENDING) {
                PENDING.remove(id);
            }
            return false;
        }
    }

    static void deliver(Context c, Intent i) {
        final Callback callback;
        int id = i.getIntExtra(EXTRA_ID, 0);
        synchronized (PENDING) {
            callback = PENDING.get(id);
            PENDING.remove(id);
        }
        Bundle r = i.getBundleExtra(EXTRA_RESULT);
        if (callback == null || r == null) return;
        final String stdout = r.getString(RESULT_STDOUT, "");
        final String failure = failure(c, r, stdout);
        new Handler(Looper.getMainLooper()).post(() -> {
            if (failure != null) callback.onFailure(failure);
            else callback.onOutput(stdout);
        });
    }

    /** null 是命令正常运行了。装了 xdesx 又有输出时就用输出，退出码不算数。 */
    private static String failure(Context c, Bundle r, String stdout) {
        String errmsg = r.getString(RESULT_ERRMSG, ""), stderr = r.getString(RESULT_STDERR, "");
        if (r.getInt(RESULT_ERR, Activity.RESULT_OK) != Activity.RESULT_OK) {
            Log.w(TAG, "Termux refused the command: " + errmsg);
            if (errmsg.contains("allow-external-apps")) return c.getString(R.string.xd_termux_not_allowed);
            return c.getString(R.string.xd_termux_refused, firstLine(errmsg));
        }
        // 输出里还会有命令之间的 echo，所以先看是不是没装
        int exit = r.getInt(RESULT_EXIT, 0);
        if (exit == EXIT_NOT_FOUND || stderr.contains("xdesx: No such file")) return c.getString(R.string.xd_termux_no_xdesx, installLine(null));
        if (!stdout.trim().isEmpty()) return null;
        if (exit != 0 || !stderr.trim().isEmpty()) return c.getString(R.string.xd_termux_failed, exit, firstLine(stderr));
        return null;
    }

    private static String firstLine(String s) {
        String t = s.trim();
        int n = t.indexOf('\n');
        return n < 0 ? t : t.substring(0, n);
    }
}
