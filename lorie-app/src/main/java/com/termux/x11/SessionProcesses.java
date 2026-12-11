package com.termux.x11;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;

/**
 * The session's processes, decided from a process table: which of this app's processes belong to the session, which of
 * them is the SSH server, and whether the desktop is really up. BuiltinLinux fills the table from /proc; the check in
 * lorie-app/src/test/lifecycle replays the same decisions over a phone's own {@code ps -ef}, where the kernel's view is
 * only a list of strings.
 *
 * <p>A guest program's own /proc entry tells nothing: its command line is the guest's ("pipewire", "sh" - names the
 * app's own shell uses too), and /proc/&lt;pid&gt;/exe is no identity here: reading another process's executable is a
 * ptrace question, an app's processes are not dumpable, and Android answers "no" for most of them. The command line and
 * the stat of a process of its uid are readable, so a session is found by the command line the app gave its roots, and
 * the rest of it by the parent links.
 */
final class SessionProcesses {
    /** One process, as /proc/&lt;pid&gt; has it: the pid, its parent, and the whole command line (NULs as spaces). */
    static final class P {
        final int pid, ppid;
        final String cmd;

        P(int pid, int ppid, String cmd) {
            this.pid = pid;
            this.ppid = ppid;
            this.cmd = cmd;
        }
    }

    private SessionProcesses() {
    }

    /**
     * The session's processes: the trees of what the app started for the system - a Burrow loader, the desktop's X
     * server, the video helper - plus everything below them, and nothing else of the app's uid. A guest program always
     * belongs to one of those trees: a loader is a subreaper, so a program whose parent died is adopted by it rather
     * than by init.
     */
    static List<Integer> of(List<P> table, String burrow, String helper, String xName) {
        List<Integer> out = new ArrayList<>();
        Map<Integer, P> byPid = byPid(table);
        HashSet<Integer> roots = new HashSet<>();
        for (P p : table) {
            if (p.cmd.startsWith(burrow) || p.cmd.startsWith(helper) || p.cmd.startsWith(xName)) {
                roots.add(p.pid);
                out.add(p.pid);
            }
        }
        for (P p : table) {
            if (roots.contains(p.pid)) continue;
            for (int q = p.pid; ; ) {
                P up = byPid.get(q);
                if (up == null) break;                        // the app itself, or init: not in a session's tree
                P above = byPid.get(up.ppid);
                if (above == null) break;                     // the chain left this app's processes
                if (roots.contains(above.pid)) { out.add(p.pid); break; }
                q = above.pid;
            }
        }
        return out;
    }

    /**
     * The SSH server or one of its sessions: its launcher (Burrow running xdesk-sshd), sshd itself ("sshd ..." or
     * "sshd: ..." as its title), or anything started under one of them.
     */
    static boolean ssh(List<P> table, int pid) {
        Map<Integer, P> byPid = byPid(table);
        for (int i = 0, q = pid; i < 12 && q > 1; i++) {
            P p = byPid.get(q);
            if (p == null) return false;
            if (p.cmd.contains("xdesk-sshd") || p.cmd.startsWith("sshd") || p.cmd.contains("/sshd ")
                    || p.cmd.endsWith("/sshd")) return true;
            q = p.ppid;
        }
        return false;
    }

    /** A desktop's X server: the app starts it under the name of the display it serves. */
    static boolean x(List<P> table, String xName) {
        for (P p : table) if (p.cmd.startsWith(xName)) return true;
        return false;
    }

    /**
     * The desktop runs: its X server and its guest session both. An X server alone is a screen with nothing on it -
     * black but for the pointer - and the app called that RUNNING (beta.48: the session had ended, the X stayed, and the
     * only way back was a force-stop). X dying is the other half of the same case.
     *
     * @param display the desktop's display as the app gives it to the session ("DISPLAY=:1"): the app session's own
     *     session runs the same script with ":19", and the SSH server's loader carries ":1" too (it is no session of
     *     the desktop), so the script is what tells them apart. The argument's own trailing space is what keeps ":1"
     *     from matching ":19".
     */
    static boolean desktopRunning(List<P> table, String xName, String display, String session) {
        boolean x = false, shell = false;
        String env = display + " ";
        String runs = "sh " + session;
        for (P p : table) {
            if (p.cmd.startsWith(xName)) x = true;
            else if (p.cmd.contains(env) && p.cmd.endsWith(runs)) shell = true;
            if (x && shell) return true;
        }
        return false;
    }

    /**
     * The native desktop's shell (XdesxRuntime's session.sh) and its X server, by pid: the app's own desktop at ":19",
     * which is the app and not a session of the system. Counted, because two of them - or a shell whose X is gone -
     * is a desktop attached to its own old X: nothing drawn, and nothing starts it again.
     */
    static List<Integer> nativeShells(List<P> table, String script) {
        List<Integer> out = new ArrayList<>();
        for (P p : table) if (p.cmd.contains(script)) out.add(p.pid);
        return out;
    }

    private static Map<Integer, P> byPid(List<P> table) {
        Map<Integer, P> map = new HashMap<>();
        for (P p : table) map.put(p.pid, p);
        return map;
    }
}
