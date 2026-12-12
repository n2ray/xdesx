package com.termux.x11;

import com.termux.x11.app.R;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;

/**
 * Keeps xdesx running while its desktop and its Linux session do: the app's own desktop at :19 (XdesxRuntime's) and
 * the programs of the app session (XdesxLinux) are xdesx's own child processes, and an app without a foreground
 * service is frozen in the background (cached apps freezer) or killed.
 *
 * <p>One system, one session, one service. The session may be the desktop, the app session or SSH alone — the
 * notification says which, and the microphone and camera types are the app session's alone (only its programs get
 * the phone's microphone and cameras, LinuxMic and LinuxCamera). Two services kept two sessions alive at once
 * (survey 8.2); they could not both be right for one rootfs.
 *
 * <p>Its notification can also keep the CPU awake, as Termux's does (owner, 24 November): with the screen off and only
 * SSH running nothing else holds a wake lock, and the phone sleeps under an open SSH session. Off by default; it goes
 * with the service.
 */
public class LinuxService extends Service {
    private static final String CHANNEL = "builtin_linux";
    private static final String ACTION_STOP = "stop", ACTION_STOP_SSH = "stop-ssh", ACTION_WAKE = "wake";
    /** The app session's service (XdesxLinux): its notification, and the microphone and camera types. */
    private static final String EXTRA_APPS = "apps";
    private static final int ID = 7140;

    /** The app session's process while it runs: what makes this service the app session's, and when it goes. */
    private static volatile Process apps;

    private final Handler main = new Handler(Looper.getMainLooper());
    /** The process this instance already watches: a re-delivered intent (a permission just allowed) must not add another. */
    private Process watched;

    /**
     * Starts (or refreshes) the one session's service: {@code appSession} for XdesxLinux's, else the desktop's or
     * SSH's. Throws what the system refuses (Android 12+ does not allow a background start): the callers decide.
     */
    static void start(Context c, boolean appSession) {
        c.startForegroundService(new Intent(c, LinuxService.class).putExtra(EXTRA_APPS, appSession));
    }

    /** The app session started: this service keeps the app alive for it, with its own notification and types. */
    static synchronized void appsStarted(Context c, Process session) {
        // First, so the service's own start already knows whose session it is (watch() reads it)
        apps = session;
        try {
            start(c, true);
        } catch (RuntimeException e) {
            android.util.Log.w("xdesx", "Linux session notification unavailable", e);
        }
    }

    /** The microphone or camera was just allowed, with the app in front: the running service takes its type. */
    static synchronized void appsPermissionGranted(Context c) {
        if (apps == null) return;
        try {
            start(c, true);
        } catch (RuntimeException e) {
            android.util.Log.w("xdesx", "Ubuntu session notification unavailable", e);
        }
    }

    /** Nothing of the system runs any more — no desktop, no SSH, no app session: the service goes with the session. */
    static void stopIfIdle(Context c) {
        if (BuiltinLinux.get(c).sessionRunning()) return;
        c.stopService(new Intent(c, LinuxService.class));
    }

    /** True while the app session (XdesxLinux) of this process runs: its guest session is alive. */
    static boolean appsRunning() {
        Process p = apps;
        return p != null && p.isAlive();
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent != null ? intent.getAction() : null;
        BuiltinLinux linux = BuiltinLinux.get(this);
        final boolean appSession = intent != null ? intent.getBooleanExtra(EXTRA_APPS, apps != null) : apps != null;
        if (ACTION_STOP_SSH.equals(action)) {
            linux.setSsh(false);
        } else if (ACTION_STOP.equals(action)) {
            linux.stop();
        } else if (ACTION_WAKE.equals(action)) {
            // The same one wake lock the rest of the app holds (XdesxWake): "why is the CPU awake" has one answer
            if (XdesxWake.held(XdesxWake.Reason.KEEP_AWAKE)) XdesxWake.off(this, XdesxWake.Reason.KEEP_AWAKE);
            else XdesxWake.on(this, XdesxWake.Reason.KEEP_AWAKE);
        }
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.xd_bl_title), NotificationManager.IMPORTANCE_LOW));
        try {
            startForeground(ID, notification(linux, appSession), types(appSession));
        } catch (SecurityException e) {
            // Started from the background (Android 14+): no microphone or camera while the app is not shown
            android.util.Log.w("xdesx", "foreground service without the microphone and camera", e);
            startForeground(ID, notification(linux, appSession), types(false));
        }
        if (appSession) watch(apps);
        return START_NOT_STICKY;
    }

    /**
     * The session's foreground types. specialUse is the session itself — a desktop of a system this app owns, which
     * Android 14+ needs a reason for; mediaPlayback is the session's sound, played by this app; the microphone and the
     * cameras are the app session's programs only (LinuxMic, LinuxCamera), and only while the app is in front.
     */
    private int types(boolean appSession) {
        int type = ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK;
        if (android.os.Build.VERSION.SDK_INT >= 34) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE;
        if (!appSession) return type;
        if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == android.content.pm.PackageManager.PERMISSION_GRANTED)
            type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE;
        if (checkSelfPermission(android.Manifest.permission.CAMERA) == android.content.pm.PackageManager.PERMISSION_GRANTED)
            type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_CAMERA;
        return type;
    }

    /** When the app session's process ends: SSH alone still needs the app alive, otherwise nothing does (stopIfIdle). */
    private void watch(final Process session) {
        if (session == null || session == watched) return;
        watched = session;
        new Thread(() -> {
            BuiltinLinux.get(this).updateGuestNetworkWatch();
            try {
                session.waitFor();
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return;
            }
            BuiltinLinux.get(this).updateGuestNetworkWatch();
            main.post(() -> {
                synchronized (LinuxService.class) {
                    if (apps != session) return;
                    apps = null;
                }
                // SSH kept running on its own: the notification is its again; else the service has nothing to keep
                BuiltinLinux linux = BuiltinLinux.get(this);
                if (linux.sshRunning()) startForeground(ID, notification(linux, false), types(false));
                else stopIfIdle(this);
            });
        }, "xdesk-session-exit").start();
    }

    private Notification notification(BuiltinLinux linux, boolean appSession) {
        boolean ssh = !appSession && linux.xdesx() && linux.sshEnabled();
        boolean awake = XdesxWake.held(XdesxWake.Reason.KEEP_AWAKE);
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, XdesxActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stop = PendingIntent.getService(this, 1,
                new Intent(this, LinuxService.class).setAction(ssh ? ACTION_STOP_SSH : ACTION_STOP), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent toggle = PendingIntent.getService(this, 2,
                new Intent(this, LinuxService.class).setAction(ACTION_WAKE), PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.xdesx_notification)
                .setContentTitle(getString(ssh ? R.string.xd_bl_ssh_section : R.string.xd_bl_running_notification))
                .setContentIntent(open)
                .setOngoing(true);
        // The app session ends from its own page: stopping the system under it would be the desktop's stop, not its own
        if (!appSession) b.addAction(new Notification.Action.Builder(null, getString(R.string.xd_dev_stop), stop).build());
        b.addAction(new Notification.Action.Builder(null,
                    getString(awake ? R.string.xd_bl_wake_release : R.string.xd_bl_wake_hold), toggle).build());
        if (awake) b.setContentText(getString(R.string.xd_bl_wake_held));
        return b.build();
    }

    @Override public void onDestroy() {
        XdesxWake.off(this, XdesxWake.Reason.KEEP_AWAKE);
        super.onDestroy();
    }

    @Override public IBinder onBind(Intent intent) { return null; }
}
