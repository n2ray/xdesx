package com.termux.x11;

import android.system.ErrnoException;
import android.system.Os;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * The process table the accounting reads: every process of this app's uid, with its parent and its whole command line.
 * It needs the device (proc, the app's uid) and so it is not part of the decision: {@link SessionProcesses} decides
 * over a table, which is why the check in lorie-app/src/test/lifecycle can replay a phone's own {@code ps -ef}.
 */
final class ProcessTable {
    private ProcessTable() {
    }

    /** Every process of this app's uid, read from /proc: the app's own process is not in it (it reads, it is no session). */
    static List<SessionProcesses.P> read() {
        return read(new File("/proc").listFiles());
    }

    /** Recheck both identities and their parent relationship before trusting cached PIDs. */
    static boolean desktopAlive(int shell, int x, String script, String name) {
        if (shell <= 0 || x <= 0) return false;
        File[] pair = {new File("/proc/" + shell), new File("/proc/" + x)};
        return SessionProcesses.desktop(read(pair), script, name);
    }

    private static List<SessionProcesses.P> read(File[] procs) {
        List<SessionProcesses.P> out = new ArrayList<>();
        if (procs == null) return out;
        int me = android.os.Process.myPid(), uid = android.os.Process.myUid();
        for (File p : procs) {
            int pid;
            try {
                pid = Integer.parseInt(p.getName());
            } catch (NumberFormatException notAProcess) {
                continue;
            }
            if (pid == me) continue;
            try {
                if (Os.stat(p.getPath()).st_uid != uid) continue;
            } catch (ErrnoException gone) {
                continue;
            }
            int ppid = parentOf(pid);   // -1 for a zombie, and for one that ended meanwhile
            if (ppid < 0) continue;
            out.add(new SessionProcesses.P(pid, ppid, cmdline(pid)));
        }
        return out;
    }

    /** One process's whole command line, or "" (gone, or another app's). */
    private static String cmdline(int pid) {
        try (FileInputStream in = new FileInputStream("/proc/" + pid + "/cmdline")) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream(1024);
            byte[] b = new byte[4096];
            for (int n; (n = in.read(b)) > 0 && out.size() < 65536; ) out.write(b, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8).replace('\0', ' ').trim();
        } catch (IOException | RuntimeException gone) {
            return "";
        }
    }

    /**
     * A process's parent, or -1 when it is gone or a zombie. /proc/&lt;pid&gt;/stat is "pid (comm) state ppid ...", and
     * comm may hold both ")" and spaces, so the last ")" is where the state and the parent begin.
     *
     * <p>An orphan is a row like any other, with the parent that took it (init for a shell's children, the Burrow loader
     * for a program of the guest's): the desktop's X server outliving its shell is an orphan, and it must be in the table
     * for the app to see it and end it.
     */
    private static int parentOf(int pid) {
        try (FileInputStream in = new FileInputStream("/proc/" + pid + "/stat")) {
            byte[] b = new byte[512];
            int n = in.read(b);
            if (n <= 0) return -1;
            int end = n - 1;
            while (end > 0 && b[end] != ')') end--;
            if (end + 3 >= n || b[end + 2] == 'Z') return -1;
            int i = end + 3, v = 0;
            while (i < n && b[i] == ' ') i++;
            while (i < n && b[i] >= '0' && b[i] <= '9') v = v * 10 + (b[i++] - '0');
            return v > 0 ? v : -1;
        } catch (IOException e) {
            return -1;
        }
    }
}
