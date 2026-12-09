package com.termux.x11;

import com.termux.x11.app.R;
import android.app.Dialog;
import android.content.Context;
import android.graphics.Typeface;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * The built-in Linux in two pages (DEVICES.md §5: adding only connects, the device list manages):
 * - Add device › Linux › Built-in Linux (add): only the install, its progress and what it is; once installed,
 *   that it is added and a way to its device page.
 * - Its row in the device list (manage): start and stop, opening the desktop, the GPU switch, the space it takes,
 *   the logs, reset (keeping the home or not) and removing it.
 */
final class BuiltinLinuxPage {
    private final Context c;
    private final SettingsUi s;
    private final BuiltinLinux bl;
    private final boolean manage;
    private LinearLayout content;
    private Dialog dialog;
    /** Measured off the main thread when the page opens and after each change. */
    private volatile long usageMb = -1;

    private BuiltinLinuxPage(Context c, boolean manage) {
        this.c = c;
        this.manage = manage;
        s = new SettingsUi(c);
        bl = BuiltinLinux.get(c);
    }

    /** Add device › Linux › Built-in Linux: the install. */
    static Dialog add(Context c) {
        return new BuiltinLinuxPage(c, false).show();
    }

    /** The device list's built-in Linux: managing it. */
    static Dialog manage(Context c) {
        return new BuiltinLinuxPage(c, true).show();
    }

    private Dialog show() {
        content = new LinearLayout(c);
        content.setOrientation(LinearLayout.VERTICAL);
        final BuiltinLinux.Listener l = this::fill;
        bl.addListener(l);
        fill();
        measure();
        dialog = s.page(c.getString(R.string.xd_bl_title), content);
        dialog.setOnDismissListener(x -> bl.removeListener(l));
        return dialog;
    }

    private void measure() {
        new Thread(() -> {
            usageMb = bl.usageMb();
            content.post(this::fill);
        }, "builtin-linux-du").start();
    }

    /** Installed or not, as last seen: when it changes the device list gains or loses its row. */
    private Boolean installed;

    private void fill() {
        boolean now = bl.installed();
        if (installed != null && installed != now) Devices.get(c).touch();
        installed = now;
        // Removed (from this page or meanwhile): the device is gone, and its page with it
        if (manage && !now && bl.state() == BuiltinLinux.State.NOT_INSTALLED) {
            if (dialog != null) dialog.dismiss();
            else content.post(() -> { if (dialog != null) dialog.dismiss(); });
            return;
        }
        content.removeAllViews();
        if (manage) fillManage();
        else fillAdd();
    }

    /** Add device: only the install. Once it is installed the device is added; managing it is on its device page. */
    private void fillAdd() {
        BuiltinLinux.State st = bl.state();
        LinearLayout state = s.card(content);
        String note = bl.progress();
        if (note == null) note = bl.error();
        if (st == BuiltinLinux.State.NOT_INSTALLED || st == BuiltinLinux.State.INSTALLING) {
            s.dotRow(state, false, c.getString(label(st)), note);
            if (st == BuiltinLinux.State.NOT_INSTALLED)
                s.accentRow(state, c.getString(R.string.xd_bl_install),
                    c.getString(bl.imageCached() ? R.string.xd_bl_install_local_note : R.string.xd_bl_install_note), bl::install);
        } else {
            s.dotRow(state, true, c.getString(R.string.xd_bl_added), c.getString(R.string.xd_bl_added_note));
            s.linkRow(state, c.getString(R.string.xd_bl_manage), null, "", () -> {
                if (dialog != null) dialog.dismiss();
                manage(c);
            });
        }
        LinearLayout about = s.section(content, c.getString(R.string.xd_bl_about));
        s.infoRow(about, c.getString(R.string.xd_bl_about_what), c.getString(R.string.xd_bl_about_what_note), null);
        s.infoRow(about, c.getString(R.string.xd_bl_about_termux), c.getString(R.string.xd_bl_about_termux_note), null);
    }

    /** The device page: start and stop, the GPU, upkeep, reset and removal. */
    private void fillManage() {
        BuiltinLinux.State st = bl.state();
        LinearLayout state = s.card(content);
        boolean on = st == BuiltinLinux.State.RUNNING;
        String note = bl.progress();
        if (note == null) note = bl.error();
        s.dotRow(state, on, c.getString(label(st)), note);
        switch (st) {
            case STOPPED:
                s.accentRow(state, c.getString(R.string.xd_bl_start), c.getString(R.string.xd_bl_start_note), bl::start);
                break;
            case RUNNING:
                s.accentRow(state, c.getString(R.string.xd_bl_open), c.getString(R.string.xd_bl_open_note), () -> {
                    Runnable attach = BuiltinLinux.attachHook;
                    if (attach != null) attach.run();
                });
                s.stopRowIn(state, c.getString(R.string.xd_dev_stop), c.getString(R.string.xd_bl_stop_note), bl::stop);
                break;
            default:
                break;
        }
        boolean idle = st == BuiltinLinux.State.STOPPED || st == BuiltinLinux.State.RUNNING;

        LinearLayout gfx = s.section(content, c.getString(R.string.xd_bl_graphics));
        s.switchRow(gfx, c.getString(R.string.xd_bl_gpu), c.getString(R.string.xd_bl_gpu_note), bl.gpu(), v -> {
            bl.setGpu(v);
            if (bl.state() == BuiltinLinux.State.RUNNING)
                android.widget.Toast.makeText(c, R.string.xd_bl_gpu_restart, android.widget.Toast.LENGTH_LONG).show();
        });

        fillSecurity(content);

        DeviceSettings.phoneImeSection(c, content, Devices.LINUX + Devices.BUILTIN);

        fillSsh();

        fillBackground();

        LinearLayout keep = s.section(content, c.getString(R.string.xd_bl_upkeep));
        s.infoRow(keep, c.getString(R.string.xd_bl_space),
            usageMb < 0 ? null : c.getString(R.string.xd_bl_space_mb, usageMb),
            c.getString(R.string.xd_bl_space_free, BuiltinLinux.size(bl.freeBytes(bl.rootfs))));
        // The shared folder is a second volume on the same phone, with the same limits: what a copy into it costs is
        // what /data has left (survey 5.3, gap 4).
        java.io.File shared = XdesxFiles.sharedRoot(c);
        s.infoRow(keep, "/mnt/xdesx", null,
            shared == null ? c.getString(R.string.xd_dev_state_not_running)
                : c.getString(R.string.xd_bl_space_free_note, BuiltinLinux.size(bl.freeBytes(shared))));
        s.linkRow(keep, c.getString(R.string.xd_bl_log), c.getString(R.string.xd_bl_log_note), "", this::showLog);
        if (idle) {
            // The one thing an uninstall cannot take with it: a copy of /home/xdesk on the phone's own storage.
            s.linkRow(keep, c.getString(R.string.xd_bl_backup), c.getString(R.string.xd_bl_backup_note), "",
                () -> new Thread(() -> {
                    java.io.File dir = bl.backupHome();
                    String text = dir != null ? dir.getPath() : c.getString(R.string.xd_bl_backup_failed);
                    new android.os.Handler(android.os.Looper.getMainLooper())
                        .post(() -> android.widget.Toast.makeText(c, text, android.widget.Toast.LENGTH_LONG).show());
                }, "xdesk-home-backup").start());
            s.linkRow(keep, c.getString(R.string.xd_bl_reset), c.getString(R.string.xd_bl_reset_note), "", () ->
                s.confirm(c.getString(R.string.xd_bl_reset_confirm_title), c.getString(R.string.xd_bl_reset_confirm),
                    c.getString(R.string.xd_bl_reset_action), SettingsUi.LEVEL_STOP, () -> { bl.reset(true); measureLater(); }));
            s.dangerRowIn(keep, c.getString(R.string.xd_bl_remove), c.getString(R.string.xd_bl_remove_note), () ->
                s.confirm(c.getString(R.string.xd_bl_remove_confirm_title), c.getString(R.string.xd_bl_remove_confirm),
                    c.getString(R.string.xd_bl_remove_action), SettingsUi.LEVEL_DANGER, () -> { bl.removeAll(); measureLater(); }));
        }
    }

    /**
     * What this desktop is not (docs/security.md): the boundary a user has to know before installing a
     * Linux program - Android holds the phone, the desktop is one user, and the programs in it trust
     * each other. Three lines and the page, no setting: a section of its own so the rest of this page
     * can change around it.
     */
    private void fillSecurity(LinearLayout content) {
        LinearLayout sec = s.section(content, c.getString(R.string.xd_bl_security_section));
        s.infoRow(sec, c.getString(R.string.xd_bl_security_boundary), c.getString(R.string.xd_bl_security_boundary_note), null);
        s.infoRow(sec, c.getString(R.string.xd_bl_security_storage), c.getString(R.string.xd_bl_security_storage_note), null);
        s.infoRow(sec, c.getString(R.string.xd_bl_security_mic), c.getString(R.string.xd_bl_security_mic_note), null);
        s.linkRow(sec, c.getString(R.string.xd_bl_security_page), c.getString(R.string.xd_bl_security_page_note), "", () ->
            c.startActivity(new android.content.Intent(android.content.Intent.ACTION_VIEW,
                android.net.Uri.parse("https://github.com/n2ray/xdesk/blob/main/docs/security.md"))
                .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)));
    }

    /**
     * SSH access, the one way in to manage the system (n2ray/xdesk-linux docs/design-ssh-access.md): the switch (off by
     * default), where it can be reached, the network switch (off: this phone only), the public keys. Keys only, never
     * passwords: any app on the phone can reach 127.0.0.1.
     */
    private void fillSsh() {
        LinearLayout ssh = s.section(content, c.getString(R.string.xd_bl_ssh_section));
        int phase = bl.sshPhase();
        if (phase != BuiltinLinux.SSH_IDLE) {
            // Between states the switch waits (owner, 24 November): it turns once SSH has really stopped or started
            s.infoRow(ssh, c.getString(R.string.xd_bl_ssh), c.getString(R.string.xd_bl_ssh_note, bl.sshPort()),
                c.getString(phase == BuiltinLinux.SSH_STOPPING ? R.string.xd_bl_ssh_stopping : R.string.xd_bl_ssh_starting));
        } else {
            s.switchRow(ssh, c.getString(R.string.xd_bl_ssh), c.getString(R.string.xd_bl_ssh_note, bl.sshPort()), bl.sshEnabled(), bl::setSsh);
        }
        if (!bl.sshEnabled()) return;
        boolean up = bl.sshRunning();
        s.infoRow(ssh, c.getString(R.string.xd_bl_ssh_where), addresses(),
            c.getString(up ? R.string.xd_dev_state_running : R.string.xd_dev_state_not_running));
        // The system stopped: SSH alone, without starting the desktop
        if (phase == BuiltinLinux.SSH_IDLE && !up && bl.state() == BuiltinLinux.State.STOPPED)
            s.linkRow(ssh, c.getString(R.string.xd_bl_ssh_start), c.getString(R.string.xd_bl_ssh_start_note), "", bl::startSsh);
        // Running: again with the keys and settings of now, the open sessions ended
        if (phase == BuiltinLinux.SSH_IDLE && up)
            s.linkRow(ssh, c.getString(R.string.xd_bl_ssh_restart), c.getString(R.string.xd_bl_ssh_restart_note), "", bl::restartSsh);
        s.switchRow(ssh, c.getString(R.string.xd_bl_ssh_lan), c.getString(R.string.xd_bl_ssh_lan_note), bl.sshLan(), bl::setSshLan);
        java.util.List<String> keys = bl.sshKeys();
        if (keys.isEmpty()) s.infoRow(ssh, c.getString(R.string.xd_bl_ssh_no_keys), c.getString(R.string.xd_bl_ssh_no_keys_note), null);
        for (final String k : keys) {
            String[] parts = k.split(" ", 3);
            String type = parts[0], body = parts.length > 1 ? parts[1] : "";
            String name = parts.length > 2 ? parts[2] : type;
            String tail = body.length() > 12 ? "…" + body.substring(body.length() - 12) : body;
            TextView v = s.valueRow(ssh, name, type + " " + tail, c.getString(R.string.xd_bl_ssh_key_remove), () ->
                s.confirm(c.getString(R.string.xd_bl_ssh_key_remove_title, name), c.getString(R.string.xd_bl_ssh_key_remove_note),
                    c.getString(R.string.xd_bl_ssh_key_remove), SettingsUi.LEVEL_DANGER, () -> bl.removeSshKey(k)));
            v.setTextColor(Style.DANGER);
        }
        s.linkRow(ssh, c.getString(R.string.xd_bl_ssh_add_key), c.getString(R.string.xd_bl_ssh_add_key_note), "", () ->
            s.input(c.getString(R.string.xd_bl_ssh_add_key), c.getString(R.string.xd_bl_ssh_add_key_note), "ssh-ed25519 AAAA…", "",
                android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS,
                c.getString(R.string.xd_bl_ssh_add), text -> {
                    if (bl.addSshKey(text)) return true;
                    android.widget.Toast.makeText(c, R.string.xd_bl_ssh_bad_key, android.widget.Toast.LENGTH_LONG).show();
                    return false;
                }, null));
    }

    /** Where SSH can be reached: this phone only, or also its Wi-Fi / Tailscale addresses. */
    private String addresses() {
        int port = bl.sshPort();
        String user = bl.xdesx() ? "xdesk" : "root";
        StringBuilder sb = new StringBuilder("ssh -p " + port + " " + user + "@127.0.0.1");
        if (!bl.sshLan()) return sb.toString();
        try {
            for (java.net.NetworkInterface ni : java.util.Collections.list(java.net.NetworkInterface.getNetworkInterfaces())) {
                if (!ni.isUp() || ni.isLoopback()) continue;
                for (java.net.InetAddress a : java.util.Collections.list(ni.getInetAddresses())) {
                    // sshd listens on both families when it listens at all (:: covers v4 too): a global v6 address is
                    // as reachable as a v4 one, and the panel said IPv4 only (survey 6.1).
                    if (a.isLinkLocalAddress() || a.isLoopbackAddress() || a.isMulticastAddress()) continue;
                    if (!(a instanceof java.net.Inet4Address) && !(a instanceof java.net.Inet6Address)) continue;
                    sb.append("\n").append(ni.getName().startsWith("tun") ? "Tailscale " : ni.getName() + " ")
                        .append(a.getHostAddress());
                }
            }
        } catch (java.net.SocketException ignored) { }
        return sb.toString();
    }

    /**
     * "Background &amp; power": the two things Android is allowed to do to a desktop nobody is looking at, what happens
     * without them, and one tap each to remove them. It also says what the phone's governor is doing to the clocks, read
     * at the last start — the difference between a slow desktop and a throttled one.
     */
    private void fillBackground() {
        LinearLayout bg = s.section(content, c.getString(R.string.xd_bl_background));
        if (Background.batteryExempt(c)) {
            s.infoRow(bg, c.getString(R.string.xd_bl_battery), c.getString(R.string.xd_bl_battery_note),
                c.getString(R.string.xd_bl_battery_on));
        } else {
            s.linkRow(bg, c.getString(R.string.xd_bl_battery), c.getString(R.string.xd_bl_battery_note),
                c.getString(R.string.xd_bl_battery_off), this::askBatteryExemption);
        }
        Background.State children = Background.childProcesses(c);
        String value = c.getString(children == Background.State.ON ? R.string.xd_bl_children_on
                : children == Background.State.OFF ? R.string.xd_bl_children_off : R.string.xd_bl_children_unknown);
        s.linkRow(bg, c.getString(R.string.xd_bl_children), c.getString(R.string.xd_bl_children_note), value,
            this::applyChildProcessExemption);
        String caps = Background.cpuCaps();
        s.infoRow(bg, c.getString(R.string.xd_bl_cpu), c.getString(R.string.xd_bl_cpu_note),
            caps.startsWith("capped") ? c.getString(R.string.xd_bl_cpu_capped, caps.substring(7))
                : caps.startsWith("full") ? c.getString(R.string.xd_bl_cpu_full, caps.substring(5).trim())
                : c.getString(R.string.xd_bl_cpu_unknown));
        long[] load = Background.load(c);
        s.infoRow(bg, c.getString(R.string.xd_bl_procs), c.getString(R.string.xd_bl_procs_note),
            load[0] + " · " + load[1] + " MB");
    }

    private void askBatteryExemption() {
        if (c instanceof android.app.Activity) Background.requestBatteryExemption((android.app.Activity) c);
        else try {
            c.startActivity(new android.content.Intent(
                    android.provider.Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)
                .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (RuntimeException e) {
            android.widget.Toast.makeText(c, R.string.xd_bl_children_failed, android.widget.Toast.LENGTH_LONG).show();
        }
        // The dialog answers later; the row is right again when the page is opened next
    }

    /**
     * Removes Android's child-process limit the ways the ROMs allow: {@code device_config} through the shell server
     * (HyperOS and the other Chinese ROMs, which ignore the setting and leave it untouched), then AOSP's setting. The
     * result is read back, not assumed; when the phone refuses, Developer options is opened at the switch.
     */
    private void applyChildProcessExemption() {
        new Thread(() -> {
            StringBuilder detail = new StringBuilder();
            Background.State after = Background.applyChildProcessExemption(c, detail);
            content.post(() -> {
                fill();
                if (after == Background.State.ON) {
                    android.widget.Toast.makeText(c, R.string.xd_bl_children_applied, android.widget.Toast.LENGTH_LONG).show();
                } else {
                    android.widget.Toast.makeText(c, R.string.xd_bl_children_failed, android.widget.Toast.LENGTH_LONG).show();
                    try { c.startActivity(Background.developerOptions().addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)); }
                    catch (RuntimeException ignored) { }
                }
            });
        }, "xdesx-child-processes").start();
    }

    private void measureLater() {
        content.postDelayed(this::measure, 3000);
    }

    private static int label(BuiltinLinux.State st) {
        switch (st) {
            case NOT_INSTALLED: return R.string.xd_bl_state_not_installed;
            case INSTALLING: return R.string.xd_bl_state_installing;
            case STARTING: return R.string.xd_dev_state_starting;
            case RUNNING: return R.string.xd_dev_state_running;
            case STOPPING: return R.string.xd_bl_state_stopping;
            default: return R.string.xd_dev_state_not_running;
        }
    }

    private void showLog() {
        TextView t = Style.label(c, bl.logTail(), Style.TEXT, 11);
        t.setTypeface(Typeface.MONOSPACE);
        t.setTextIsSelectable(true);
        int p = Style.dp(c, 12);
        t.setPadding(p, p, p, p);
        ScrollView sv = new ScrollView(c);
        sv.addView(t);
        s.page(c.getString(R.string.xd_bl_log), sv);
        sv.post(() -> sv.fullScroll(ScrollView.FOCUS_DOWN));
    }
}
