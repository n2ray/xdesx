package com.termux.x11;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * The session's accounting on a JVM (lorie-app/src/test/lifecycle/run.sh): what SessionProcesses decides about a
 * process table, on the tables a phone actually had. The first is beta.48's black screen, taken from the phone's own
 * {@code ps -ef} - an X server and the video helper of the desktop, no session of it, and the app's own :19 desktop
 * (session.sh, its X, its window manager, its panel) still running beside them.
 */
public final class SessionProcessesCheck {
    private static final String BURROW = "/data/app/~~DZQ5zw5Khkrh2OOvNconOw==/"
            + "io.github.n2ray.xdesx-PZ7n9DAM3Ap_LbwKeahwVA==/lib/arm64/libburrow.so";
    private static final String HELPER = "/data/app/~~DZQ5zw5Khkrh2OOvNconOw==/"
            + "io.github.n2ray.xdesx-PZ7n9DAM3Ap_LbwKeahwVA==/lib/arm64/libtermux_va.so";
    private static final String X = "xdesk-builtin-x";
    private static final String SESSION = "/usr/local/bin/xdesk-session";
    private static final String XD = "/data/user/0/io.github.n2ray.xdesx/files/xd";

    /** The app process: every root of the table is its child, and it is not in the table (the app is not a session). */
    private static final int APP = 8335;

    private static int checks;

    public static void main(String[] args) {
        beta48sBlackScreen();
        aWholeDesktop();
        theAppSessionsSessionIsNotTheDesktops();
        theSshServerIsNotTheDesktopsSession();
        aTreeIsFoundFromItsLoader();
        aStopLeavesNothing();
        twoNativeDesktopsAreCounted();
        System.out.println("SessionProcessesCheck: " + checks + " checks ok");
    }

    /** beta.48: the X server of :1 and the video helper run, the session of the desktop does not. Not a desktop. */
    private static void beta48sBlackScreen() {
        List<SessionProcesses.P> table = table(
                "28406 " + APP + " /system/bin/sh " + XD + "/session.sh",
                "28430 28406 xdesx-x11",
                "28438 28406 " + XD + "/bin/dbus-daemon --config-file=" + XD + "/dbus.conf --nofork",
                "28695 28406 " + XD + "/lib/xfce4/xfconf/xfconfd",
                "28696 28406 " + XD + "/bin/xfwm4 --compositor=on",
                "28697 28406 " + XD + "/bin/xfce4-panel --disable-wm-check",
                "28748 " + APP + " " + BURROW + " -r " + XD + "/../linux/rootfs -w /root -- /usr/bin/env -i"
                        + " PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root USER=root"
                        + " LOGNAME=root SHELL=/bin/bash TERM=xterm-256color XDESK_PHONE_STORAGE=1"
                        + " XDESX_REMOVABLE_STORAGE=1 LANG=en_US.UTF-8 DISPLAY=:1 XDESK_GPU=1 XDESK_SSH_PORT=8223"
                        + " XDESX_MANAGED_SSH=1 XDESK_SSH_LAN=1 /bin/sh /usr/local/bin/xdesk-sshd",
                "28749 28748 sshd: /usr/sbin/sshd -D -e -f /etc/xdesk/ssh/sshd_config [listener] 0 of 10-100 startups",
                "30109 " + APP + " " + X,
                "30146 " + APP + " " + HELPER + " --sock " + XD + "/../linux/rootfs/tmp/termux-va -t",
                "30807 28749 sshd-session: xdesk [priv]",
                "30822 30807 sshd-session: xdesk@notty",
                "30823 30822 ps -ef");
        List<Integer> ours = SessionProcesses.of(table, BURROW, HELPER, X);
        check("the session is the X server, the video helper and the SSH server's tree",
                sorted(ours).equals(Arrays.asList(28748, 28749, 30109, 30146, 30807, 30822, 30823)));
        check("the app's own :19 desktop is not the session's (it is the app)",
                !ours.contains(28406) && !ours.contains(28430) && !ours.contains(28697));
        check("an X server with no session is not a desktop",
                !SessionProcesses.desktopRunning(table, X, "DISPLAY=:1", SESSION));
        check("the X server is found", SessionProcesses.x(table, X));
        check("the SSH server and its sessions are the SSH server",
                SessionProcesses.ssh(table, 28748) && SessionProcesses.ssh(table, 30807)
                        && SessionProcesses.ssh(table, 30822) && SessionProcesses.ssh(table, 30823));
        check("a desktop process is not the SSH server",
                !SessionProcesses.ssh(table, 30109) && !SessionProcesses.ssh(table, 30146)
                        && !SessionProcesses.ssh(table, 28406));
        check("one native desktop (session.sh)", SessionProcesses.nativeShells(table, XD + "/session.sh")
                .equals(java.util.Collections.singletonList(28406)));
    }

    /** The same table with the desktop's session: the loader the app starts for it, and its window manager below. */
    private static void aWholeDesktop() {
        List<SessionProcesses.P> table = new ArrayList<>(beta48());
        table.add(new SessionProcesses.P(31200, APP, BURROW + " -r " + XD + "/../linux/rootfs -w /root --"
                + " /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root"
                + " TERM=xterm-256color LANG=en_US.UTF-8 DISPLAY=:1 XDESK_GPU=1 /bin/sh " + SESSION));
        table.add(new SessionProcesses.P(31240, 31200, "/usr/bin/xfwm4 --compositor=on"));
        check("an X server with its session is a desktop",
                SessionProcesses.desktopRunning(table, X, "DISPLAY=:1", SESSION));
        check("the session and what it started are the session's",
                SessionProcesses.of(table, BURROW, HELPER, X).containsAll(Arrays.asList(31200, 31240)));
    }

    /** The app session runs the same script, on the app's own X: it is not the desktop's session. */
    private static void theAppSessionsSessionIsNotTheDesktops() {
        List<SessionProcesses.P> table = new ArrayList<>(beta48());
        table.add(new SessionProcesses.P(31300, APP, BURROW + " -r " + XD + "/../linux/rootfs -w /root --"
                + " /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root"
                + " TERM=xterm-256color LANG=en_US.UTF-8 DISPLAY=:19 XDESK_GPU=1 /bin/sh " + SESSION));
        check("a session on :19 is not the desktop's session",
                !SessionProcesses.desktopRunning(table, X, "DISPLAY=:1", SESSION));
        check("... and it is still a session of the system",
                SessionProcesses.of(table, BURROW, HELPER, X).contains(31300));
    }

    /** The SSH server's loader carries DISPLAY=:1 as well (SSH alone needs no desktop): it is no session of one. */
    private static void theSshServerIsNotTheDesktopsSession() {
        List<SessionProcesses.P> table = table(
                "28748 " + APP + " " + BURROW + " -w /root -- /usr/bin/env -i DISPLAY=:1"
                        + " XDESK_SSH_PORT=8223 /bin/sh /usr/local/bin/xdesk-sshd");
        check("the SSH server's loader is not the desktop's session",
                !SessionProcesses.desktopRunning(table, X, "DISPLAY=:1", SESSION));
        check("... although it names the desktop's display",
                table.get(0).cmd.contains("DISPLAY=:1 ") && table.get(0).cmd.endsWith("sh /usr/local/bin/xdesk-sshd"));
    }

    /** A guest program is two parents below its loader (loader -> portal -> its helper): the tree finds it. */
    private static void aTreeIsFoundFromItsLoader() {
        List<SessionProcesses.P> table = table(
                "900 " + APP + " " + HELPER + " --sock /tmp/termux-va -t",
                "901 900 /usr/lib/xdg-desktop-portal/xdg-desktop-portal",
                "902 901 /usr/bin/sh -c xdg-desktop-portal-gtk",
                "903 902 /usr/libexec/xdg-permission-store",
                "910 " + APP + " /system/bin/sh " + XD + "/session.sh",
                "911 910 xdesx-x11",
                "912 " + APP + " " + X);
        List<Integer> ours = SessionProcesses.of(table, BURROW, HELPER, X);
        check("a guest program under the video helper is the session's",
                ours.containsAll(Arrays.asList(900, 901, 902, 903)));
        check("the desktop's X server is a root of the session's", ours.contains(912));
        check("the native shell's tree is not the session's", !ours.contains(910) && !ours.contains(911));
    }

    /** A stop: nothing of the uid runs. Nothing is found, and no desktop is claimed. */
    private static void aStopLeavesNothing() {
        List<SessionProcesses.P> table = new ArrayList<>();
        check("an empty table is empty", SessionProcesses.of(table, BURROW, HELPER, X).isEmpty());
        check("no desktop runs", !SessionProcesses.desktopRunning(table, X, "DISPLAY=:1", SESSION));
        check("an X server that died takes the desktop with it", !SessionProcesses.desktopRunning(
                table("31200 " + APP + " " + BURROW + " -- /usr/bin/env -i DISPLAY=:1 /bin/sh " + SESSION),
                X, "DISPLAY=:1", SESSION));
    }

    /** One native desktop at most: the shell is counted, so a second one, or a shell whose X is gone, is seen. */
    private static void twoNativeDesktopsAreCounted() {
        List<SessionProcesses.P> table = table(
                "28406 " + APP + " /system/bin/sh " + XD + "/session.sh",
                "28430 28406 xdesx-x11",
                "29000 " + APP + " /system/bin/sh " + XD + "/session.sh");
        List<Integer> shells = SessionProcesses.nativeShells(table, XD + "/session.sh");
        check("two shells are two native desktops", shells.equals(Arrays.asList(28406, 29000)));
        check("one X server is what the two of them have",
                SessionProcesses.x(table, "xdesx-x11") && !SessionProcesses.x(table, "xdesk-builtin-x"));
    }

    // ---- the table, and a check that says which one failed ----

    private static List<SessionProcesses.P> beta48() {
        return table(
                "28406 " + APP + " /system/bin/sh " + XD + "/session.sh",
                "28430 28406 xdesx-x11",
                "28748 " + APP + " " + BURROW + " -w /root -- /usr/bin/env -i DISPLAY=:1"
                        + " XDESK_SSH_PORT=8223 /bin/sh /usr/local/bin/xdesk-sshd",
                "30109 " + APP + " " + X,
                "30146 " + APP + " " + HELPER + " --sock /tmp/termux-va -t");
    }

    /** "pid ppid command line", as a phone's ps prints them. */
    private static List<SessionProcesses.P> table(String... rows) {
        List<SessionProcesses.P> out = new ArrayList<>();
        for (String row : rows) {
            String[] f = row.split(" ", 3);
            out.add(new SessionProcesses.P(Integer.parseInt(f[0]), Integer.parseInt(f[1]), f[2]));
        }
        return out;
    }

    private static List<Integer> sorted(List<Integer> pids) {
        List<Integer> out = new ArrayList<>(pids);
        java.util.Collections.sort(out);
        return out;
    }

    private static void check(String what, boolean ok) {
        checks++;
        if (!ok) throw new AssertionError(what);
    }
}
