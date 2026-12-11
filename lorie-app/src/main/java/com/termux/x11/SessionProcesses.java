package com.termux.x11;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;

/**
 * The app's processes, decided from a process table: the system's session (the Burrow loaders and what they run), the
 * SSH server among them, and the app's own desktop. {@link ProcessTable} fills the table from /proc; the check in
 * lorie-app/src/test/lifecycle replays the same decisions over a phone's own {@code ps -ef}, where the kernel's view is
 * only a list of strings. Nothing here touches the device: a table in, a decision out.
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
     * The system's session: the trees of what the app started for it - a Burrow loader, the video helper - plus
     * everything below them, and nothing else of the app's uid. A guest program always belongs to one of those trees: a
     * loader is a subreaper, so a program whose parent died is adopted by it rather than by init.
     */
    static List<Integer> of(List<P> table, String burrow, String helper) {
        List<Integer> out = new ArrayList<>();
        Map<Integer, P> byPid = byPid(table);
        HashSet<Integer> roots = new HashSet<>();
        for (P p : table) {
            if (p.cmd.startsWith(burrow) || p.cmd.startsWith(helper)) {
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
     * The SSH server or one of its sessions: its launcher (Burrow running xdesx-sshd), sshd itself ("sshd ..." or
     * "sshd: ..." as its title), or anything started under one of them.
     */
    static boolean ssh(List<P> table, int pid) {
        Map<Integer, P> byPid = byPid(table);
        for (int i = 0, q = pid; i < 12 && q > 1; i++) {
            P p = byPid.get(q);
            if (p == null) return false;
            if (p.cmd.contains("xdesx-sshd") || p.cmd.startsWith("sshd") || p.cmd.contains("/sshd ")
                    || p.cmd.endsWith("/sshd")) return true;
            q = p.ppid;
        }
        return false;
    }

    /**
     * The pid of the app's own desktop's shell - XdesxRuntime's session.sh, the one process the desktop is - or -1 when
     * it does not run. One desktop is one of them: a second shell could not draw on :19 anyway (it is one X server) and
     * would exit by itself, so two are the desktop of an earlier start that nothing ended (beta.48).
     */
    static int shell(List<P> table, String script) {
        String runs = "sh " + script;
        for (P p : table) if (p.cmd.endsWith(runs)) return p.pid;
        return -1;
    }

    /**
     * The pid of the process that runs the program {@code name}, or -1. The desktop's X server is one: session.sh
     * starts it with that nice name, so its command line begins with it.
     */
    static int program(List<P> table, String name) {
        for (P p : table) if (runs(p.cmd, name)) return p.pid;
        return -1;
    }

    /** A child of that pid that runs the program {@code name}: the desktop's X server, its panel, its window manager. */
    static int child(List<P> table, int parent, String name) {
        for (P p : table) if (p.ppid == parent && runs(p.cmd, name)) return p.pid;
        return -1;
    }

    /**
     * The desktop runs: its shell and the X server that shell started. An X server alone is a screen with nothing on it
     * - black but for the pointer - and the app called that a desktop (beta.48: the session was gone, the X stayed, and
     * the only way back was a force-stop); a shell whose X is gone draws nothing and is no desktop either.
     *
     * @param script the desktop's shell, as XdesxRuntime started it (".../files/xd/session.sh")
     * @param xName the X server of that shell ("xdesx-x11", its nice name)
     */
    static boolean desktop(List<P> table, String script, String xName) {
        int shell = shell(table, script);
        return shell >= 0 && child(table, shell, xName) >= 0;
    }

    /** The command line's first word is {@code name}, or a path ending in it ("/data/.../bin/xfce4-panel"). */
    private static boolean runs(String cmd, String name) {
        int space = cmd.indexOf(' ');
        String argv0 = space < 0 ? cmd : cmd.substring(0, space);
        return argv0.equals(name) || argv0.endsWith("/" + name);
    }

    private static Map<Integer, P> byPid(List<P> table) {
        Map<Integer, P> map = new HashMap<>();
        for (P p : table) map.put(p.pid, p);
        return map;
    }
}
