package com.termux.x11;

import com.termux.x11.app.R;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.IBinder;
import android.os.PowerManager;

/**
 * Keeps XDesk running while the built-in Linux does: its X server and session are XDesk's own child processes, and
 * an app without a foreground service is frozen in the background (cached apps freezer) or killed.
 *
 * Its notification can also keep the CPU awake, as Termux's does (owner, 24 November): with the screen off and only
 * SSH running nothing else holds a wake lock, and the phone sleeps under an open SSH session. Off by default; it goes
 * with the service.
 */
public class LinuxService extends Service {
    private static final String CHANNEL = "builtin_linux";
    private static final String ACTION_STOP = "stop", ACTION_STOP_SSH = "stop-ssh", ACTION_WAKE = "wake";
    private static final int ID = 7140;
    protected boolean appSession() { return false; }
    private PowerManager.WakeLock wake;

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent != null ? intent.getAction() : null;
        BuiltinLinux linux = BuiltinLinux.get(this);
        if (ACTION_STOP_SSH.equals(action)) {
            linux.setSsh(false);
        } else if (ACTION_STOP.equals(action)) {
            linux.stop();
        } else if (ACTION_WAKE.equals(action)) {
            if (wake == null) {
                wake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "xdesk:linux");
                wake.setReferenceCounted(false);
            }
            if (wake.isHeld()) wake.release();
            else wake.acquire();
        }
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.xd_bl_title), NotificationManager.IMPORTANCE_LOW));
        int type = ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK;
        boolean ssh = !appSession() && linux.xdesx() && linux.sshEnabled();
        if (ssh || appSession()) {
            type = android.os.Build.VERSION.SDK_INT >= 34 ? ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE : 0;
            // The Ubuntu session's sound is played by this app: media playback too, or Android's background
            // playback hardening (logged for xdesx already) mutes it once enforced
            if (appSession() && android.os.Build.VERSION.SDK_INT >= 34) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK;
        }
        // The phone's microphone for Linux programs (LinuxMic), which Android allows a service in the background
        // only with this type, given while the app is in the foreground
        int sensors = appSession() && checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)
                == android.content.pm.PackageManager.PERMISSION_GRANTED ? ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE : 0;
        // The same for the phone's cameras (LinuxCamera)
        if (appSession() && checkSelfPermission(android.Manifest.permission.CAMERA)
                == android.content.pm.PackageManager.PERMISSION_GRANTED) sensors |= ServiceInfo.FOREGROUND_SERVICE_TYPE_CAMERA;
        try {
            startForeground(appSession() ? 7141 : ID, notification(ssh), type | sensors);
        } catch (SecurityException e) {
            // Started from the background (Android 14+): no microphone or camera while the app is not shown
            android.util.Log.w("XDesk", "foreground service without the microphone and camera", e);
            startForeground(appSession() ? 7141 : ID, notification(ssh), type);
        }
        return START_NOT_STICKY;
    }

    private Notification notification(boolean ssh) {
        boolean awake = wake != null && wake.isHeld();
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, XdesxActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stop = PendingIntent.getService(this, 1,
                new Intent(this, getClass()).setAction(ssh ? ACTION_STOP_SSH : ACTION_STOP), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent toggle = PendingIntent.getService(this, 2,
                new Intent(this, getClass()).setAction(ACTION_WAKE), PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.xdesx_notification)
                .setContentTitle(getString(ssh ? R.string.xd_bl_ssh_section : R.string.xd_bl_running_notification))
                .setContentIntent(open)
                .setOngoing(true);
        if (!appSession()) b.addAction(new Notification.Action.Builder(null, getString(R.string.xd_dev_stop), stop).build());
        b.addAction(new Notification.Action.Builder(null,
                    getString(awake ? R.string.xd_bl_wake_release : R.string.xd_bl_wake_hold), toggle).build());
        if (awake) b.setContentText(getString(R.string.xd_bl_wake_held));
        return b.build();
    }

    @Override public void onDestroy() {
        if (wake != null && wake.isHeld()) wake.release();
        super.onDestroy();
    }

    @Override public IBinder onBind(Intent intent) { return null; }
}
