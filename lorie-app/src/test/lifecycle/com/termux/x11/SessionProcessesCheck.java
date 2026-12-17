package com.termux.x11;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * The accounting on a JVM (lorie-app/src/test/lifecycle/run.sh): what SessionProcesses decides about a process table, on
 * the tables a phone actually had. The first is beta.48's black screen, taken from the phone's own {@code ps -ef} - the
 * system's session was its SSH server and the video helper, and the app's own :19 desktop (session.sh, its X, its window
 * manager, its panel) was still running beside them.
 *
 * <p>That desktop is the one the app draws on (:19, XdesxRuntime's), and it is what "the desktop runs" means now: beta.49
 * asked the same question about the guest's XFCE desktop at :1, which the applications-only image has not had since
 * 0.3.x - so every start ended 127 and the app said STOPPED.
 */
public final class SessionProcessesCheck {
    private static final String BURROW = "/data/app/~~DZQ5zw5Khkrh2OOvNconOw==/"
            + "io.github.n2ray.xdesx-PZ7n9DAM3Ap_LbwKeahwVA==/lib/arm64/libburrow.so";
    private static final String HELPER = "/data/app/~~DZQ5zw5Khkrh2OOvNconOw==/"
            + "io.github.n2ray.xdesx-PZ7n9DAM3Ap_LbwKeahwVA==/lib/arm64/libtermux_va.so";
    private static final String X = "xdesx-x11";
    private static final String XD = "/data/user/0/io.github.n2ray.xdesx/files/xd";
    private static final String SCRIPT = XD + "/session.sh";
    /** The guest's session (xdesk-session) is another program, on the desktop's X: it is no desktop. */
    private static final String GUEST = "/usr/local/bin/xdesk-session";

    /** The app process: every root of the table is its child, and it is not in the table (the app is not a session). */
    private static final int APP = 8335;

    private static int checks;

    public static void main(String[] args) {
        List<SessionProcesses.P> current = table("201 " + APP + " /system/bin/sh " + SCRIPT,
                "202 201 " + X, "203 201 " + XD + "/bin/xdesx-wm --layers",
                "204 201 " + XD + "/bin/xdesx-panel", "205 201 " + XD + "/bin/xdesx-panel-helper");
        check("standalone panel belongs to the desktop", SessionProcesses.child(current,201,"xdesx-panel")==204);
        check("the app does not directly own the panel", SessionProcesses.child(current,APP,"xdesx-panel")==-1);
        beta48sBlackScreen();
        beta50sTwoDesktops();
        aDesktopWithoutOneOfItsHalves();
        theGuestsSessionIsNotTheDesktop();
        theSshServerIsNotTheSession();
        aTreeIsFoundFromItsLoader();
        aStopLeavesNothing();
        oneDesktopIsOneShellWithItsX();
        System.out.println("SessionProcessesCheck: " + checks + " checks ok");
    }

    /**
     * beta.50: two shells started in the same second, each with its own X server, the window manager under the first and
     * the panel under the second - "a shell and its X" was true of both and of neither. Two starts of one desktop are not
     * a process table's to forbid (DesktopState's job, and session.sh's own lock); what the table says is the state the
     * phone was in, and that the question "is a desktop there" is not answered by counting shells.
     */
    private static void beta50sTwoDesktops() {
        List<SessionProcesses.P> table = beta50();
        check("beta.50: the first shell has its X server", SessionProcesses.child(table, 13757, X) == 13759);
        check("beta.50: and the window manager", SessionProcesses.child(table, 13757, "xfwm4") == 13894);
        check("beta.50: but not the panel - it is the other shell's",
                SessionProcesses.child(table, 13757, "xfce4-panel") == -1);
        check("beta.50: the second shell has its own X server", SessionProcesses.child(table, 13775, X) == 13777);
        check("beta.50: ... and the panel", SessionProcesses.child(table, 13775, "xfce4-panel") == 13895);
        check("beta.50: \"a shell and its X\" is true of a desktop that is split over two sessions",
                SessionProcesses.desktop(table, SCRIPT, X));
        check("beta.50: the shell the app watched was the first one", SessionProcesses.shell(table, SCRIPT) == 13757);
    }

    /** The phone's own {@code ps -A -o PID,PPID,NAME,ARGS} at 05:32:22, after the stop and the restart. */
    private static List<SessionProcesses.P> beta50() {
        return table(
                "13757 " + APP + " /system/bin/sh " + SCRIPT,
                "13759 13757 " + X,
                "13775 " + APP + " /system/bin/sh " + SCRIPT,
                "13777 13775 " + X,
                "13894 13757 " + XD + "/bin/xfwm4 --compositor=on",
                "13895 13775 " + XD + "/bin/xfce4-panel --disable-wm-check");
    }

    /** beta.48: the desktop runs at :19; the session of the system is the SSH server and the video helper. */
    private static void beta48sBlackScreen() {
        List<SessionProcesses.P> table = beta48();
        List<Integer> ours = SessionProcesses.of(table, BURROW, HELPER);
        check("the session is the video helper and the SSH server's tree",
                sorted(ours).equals(Arrays.asList(28748, 28749, 30146, 30807, 30822, 30823)));
        check("the app's own desktop is not the system's session",
                !ours.contains(28406) && !ours.contains(28430) && !ours.contains(28697));
        check("a desktop is its shell and the X server it started",
                SessionProcesses.desktop(table, SCRIPT, X));
        check("... and the panel below that shell is what is drawn",
                SessionProcesses.child(table, 28406, "xfce4-panel") == 28697);
        check("the window manager is not the panel",
                SessionProcesses.child(table, 28406, "xfwm4") == 28696);
        check("the SSH server and its sessions are the SSH server",
                SessionProcesses.ssh(table, 28748) && SessionProcesses.ssh(table, 30807)
                        && SessionProcesses.ssh(table, 30822) && SessionProcesses.ssh(table, 30823));
        check("a desktop process is not the SSH server",
                !SessionProcesses.ssh(table, 30146) && !SessionProcesses.ssh(table, 28406));
    }

    /** Either half alone is no desktop: an X with no session (beta.48's screen), and a shell whose X is gone. */
    private static void aDesktopWithoutOneOfItsHalves() {
        check("a shell whose X server died is no desktop", !SessionProcesses.desktop(table(
                "28406 " + APP + " /system/bin/sh " + SCRIPT,
                "28438 28406 " + XD + "/bin/dbus-daemon --config-file=" + XD + "/dbus.conf --nofork",
                "28697 28406 " + XD + "/bin/xfce4-panel --disable-wm-check"), SCRIPT, X));
        check("an X server with no shell is no desktop",
                !SessionProcesses.desktop(table("28430 " + APP + " " + X), SCRIPT, X));
        check("... and the two of them are",
                SessionProcesses.desktop(table(
                        "28406 " + APP + " /system/bin/sh " + SCRIPT,
                        "28430 28406 " + X), SCRIPT, X));
    }

    /** The app session runs another script on the desktop's X: it is a session of the system, not a desktop. */
    private static void theGuestsSessionIsNotTheDesktop() {
        List<SessionProcesses.P> table = new ArrayList<>(beta48());
        table.add(new SessionProcesses.P(31300, APP, BURROW + " -r " + XD + "/../linux/rootfs -w /root --"
                + " /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root"
                + " TERM=xterm-256color LANG=en_US.UTF-8 DISPLAY=:19 XDESK_GPU=1 /bin/sh " + GUEST));
        check("the guest's session runs its own script, not the desktop's",
                SessionProcesses.shell(table, GUEST) == 31300 && SessionProcesses.shell(table, SCRIPT) == 28406
                        && SessionProcesses.program(table, GUEST) < 0);
        check("... and it is still a session of the system", SessionProcesses.of(table, BURROW, HELPER).contains(31300));
    }

    /** The SSH server binds no display and runs no desktop script: nothing about it is a desktop. */
    private static void theSshServerIsNotTheSession() {
        List<SessionProcesses.P> table = table(
                "28748 " + APP + " " + BURROW + " -w /root -- /usr/bin/env -i HOME=/root"
                        + " XDESK_SSH_PORT=8223 /bin/sh /usr/local/bin/xdesk-sshd");
        check("the SSH server's loader is no desktop", !SessionProcesses.desktop(table, SCRIPT, X));
        check("... and it has no display to name", !table.get(0).cmd.contains("DISPLAY="));
    }

    /** A guest program is two parents below its loader (loader -> portal -> its helper): the tree finds it. */
    private static void aTreeIsFoundFromItsLoader() {
        List<SessionProcesses.P> table = table(
                "900 " + APP + " " + HELPER + " --sock /tmp/termux-va -t",
                "901 900 /usr/lib/xdg-desktop-portal/xdg-desktop-portal",
                "902 901 /usr/bin/sh -c xdg-desktop-portal-gtk",
                "903 902 /usr/libexec/xdg-permission-store",
                "910 " + APP + " /system/bin/sh " + SCRIPT,
                "911 910 " + X);
        List<Integer> ours = SessionProcesses.of(table, BURROW, HELPER);
        check("a guest program under the video helper is the session's", ours.containsAll(Arrays.asList(900, 901, 902, 903)));
        check("the app's own shell and its X are not the session's", !ours.contains(910) && !ours.contains(911));
    }

    /** A stop: nothing of the uid runs. Nothing is found, and no desktop is claimed. */
    private static void aStopLeavesNothing() {
        List<SessionProcesses.P> table = new ArrayList<>();
        check("an empty table is empty", SessionProcesses.of(table, BURROW, HELPER).isEmpty());
        check("no desktop runs", !SessionProcesses.desktop(table, SCRIPT, X));
        check("a process that is gone is no desktop", SessionProcesses.shell(table, SCRIPT) < 0
                && SessionProcesses.program(table, X) < 0);
    }

    /** One desktop is one shell with its own X: a second shell's X is not the first one's, and both are counted. */
    private static void oneDesktopIsOneShellWithItsX() {
        List<SessionProcesses.P> table = table(
                "28406 " + APP + " /system/bin/sh " + SCRIPT,
                "28430 28406 " + X,
                "29000 " + APP + " /system/bin/sh " + SCRIPT);
        check("the X of the first shell is not below the second",
                SessionProcesses.child(table, 29000, X) < 0 && SessionProcesses.program(table, X) == 28430);
        check("the desktop runs while one of its shells has its X", SessionProcesses.desktop(table, SCRIPT, X)
                && SessionProcesses.shell(table, SCRIPT) == 28406);
        check("the guest's session script is not the app's",
                SessionProcesses.shell(table("31200 " + APP + " /system/bin/sh " + GUEST), SCRIPT) < 0);
    }

    // ---- the table, and a check that says which one failed ----

    private static List<SessionProcesses.P> beta48() {
        return table(
                "28406 " + APP + " /system/bin/sh " + SCRIPT,
                "28430 28406 " + X,
                "28438 28406 " + XD + "/bin/dbus-daemon --config-file=" + XD + "/dbus.conf --nofork",
                "28695 28406 " + XD + "/lib/xfce4/xfconf/xfconfd",
                "28696 28406 " + XD + "/bin/xfwm4 --compositor=on",
                "28697 28406 " + XD + "/bin/xfce4-panel --disable-wm-check",
                "28748 " + APP + " " + BURROW + " -r " + XD + "/../linux/rootfs -w /root -- /usr/bin/env -i"
                        + " PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root USER=root"
                        + " LOGNAME=root SHELL=/bin/bash TERM=xterm-256color XDESK_PHONE_STORAGE=1"
                        + " XDESK_REMOVABLE_STORAGE=1 LANG=en_US.UTF-8 XDESK_GPU=1 XDESK_SSH_PORT=8223"
                        + " XDESK_MANAGED_SSH=1 XDESK_SSH_LAN=1 /bin/sh /usr/local/bin/xdesk-sshd",
                "28749 28748 sshd: /usr/sbin/sshd -D -e -f /etc/xdesk/ssh/sshd_config [listener] 0 of 10-100 startups",
                "30146 " + APP + " " + HELPER + " --sock " + XD + "/../linux/rootfs/tmp/termux-va -t",
                "30807 28749 sshd-session: xdesk [priv]",
                "30822 30807 sshd-session: xdesk@notty",
                "30823 30822 ps -ef");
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
