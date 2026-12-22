package com.termux.x11;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.IBinder;

import com.termux.x11.app.R;

/**
 * The foreground service an install, a reset and an update run under.
 *
 * <p>Without one, the install is an ordinary background thread of an activity: leaving the app for another task lets
 * Android freeze the process (cached-apps freezer) — the download then stops mid-connection and the install fails at
 * its 30-second read timeout, which on a 437 MB download means it fails every time somebody looks at their messages. A
 * foreground service keeps the process running to the end, and the CPU stays awake with {@link XdesxWake#INSTALL} so a
 * locked screen does not pause the unpack.
 *
 * <p>It also holds the notification a user expects to be able to cancel: the cancel action goes through the same path
 * as the page's button.
 */
public class InstallService extends Service {
    private static final String CHANNEL = "install";
    private static final int ID = 7142;
    static final String EXTRA_TEXT = "text";

    /** Shows the notification and starts the service; harmless when it already runs (the text is refreshed). */
    static void begin(android.content.Context c, CharSequence text) {
        Intent i = new Intent(c, InstallService.class).putExtra(EXTRA_TEXT, text);
        try {
            c.startForegroundService(i);
        } catch (RuntimeException e) {
            android.util.Log.w("xdesx", "install foreground service unavailable", e);
        }
    }

    static void end(android.content.Context c) {
        c.stopService(new Intent(c, InstallService.class));
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        CharSequence text = intent != null ? intent.getCharSequenceExtra(EXTRA_TEXT) : null;
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.xd_bl_install_channel),
                NotificationManager.IMPORTANCE_LOW));
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, XdesxActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent cancel = PendingIntent.getService(this, 1,
                new Intent(this, InstallService.class).setAction("cancel"), PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.xdesx_notification)
                .setContentTitle(getString(R.string.xd_bl_title))
                .setContentText(text != null ? text : getString(R.string.xd_bl_installing_core))
                .setContentIntent(open)
                .addAction(new Notification.Action.Builder(null, getString(R.string.xd_bl_cancel), cancel).build())
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .build();
        // specialUse: a user-started install of a system this app owns (Android 14+ requires a declared type)
        if (android.os.Build.VERSION.SDK_INT >= 34)
            startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(ID, n);
        XdesxWake.on(this, XdesxWake.Reason.INSTALL);
        if (intent != null && "cancel".equals(intent.getAction())) BuiltinLinux.get(this).cancelDownload();
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        XdesxWake.off(this, XdesxWake.Reason.INSTALL);
        stopForeground(STOP_FOREGROUND_REMOVE);
        super.onDestroy();
    }

    @Override public IBinder onBind(Intent intent) { return null; }
}
