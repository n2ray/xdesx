package com.termux.x11;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;

/**
 * New public releases of xdesx itself: looks for one at most once a day when xdesx opens, and on request downloads it
 * from GitHub and hands it to Android's installer. Android asks the user, and only installs an APK of this package with
 * xdesx's signature and a higher version code, so nothing here has to decide whether a file can be trusted.
 *
 * The check is one request without any data of the user: where GitHub's "latest release" link leads to, which is never a
 * beta. Main thread, except where it says otherwise.
 */
final class AppUpdate {
    enum Phase { IDLE, CHECKING, DOWNLOADING, READY }
    enum Problem { NONE, CHECK, DOWNLOAD, INSTALL }

    private static final String TAG = "XdesxUpdate";
    private static final String LATEST = "https://github.com/n2ray/xdesx/releases/latest";
    private static final String RELEASES = "https://github.com/n2ray/xdesx/releases/";
    private static final String PREF_AUTO = "auto", PREF_CHECKED = "checked", PREF_LATEST = "latest", PREF_ANNOUNCED = "announced";
    private static final long CHECK_EVERY_MS = 24 * 60 * 60 * 1000L;
    private static final int TIMEOUT_MS = 15000, READ_TIMEOUT_MS = 30000;
    /** Development builds are below this and signed with another key: no release can replace them. */
    private static final int FIRST_RELEASE_CODE = 1000000;

    private static AppUpdate instance;

    static synchronized AppUpdate get(Context c) {
        if (instance == null) instance = new AppUpdate((android.app.Application)c.getApplicationContext());
        return instance;
    }

    private final android.app.Application context;
    private final SharedPreferences prefs;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final long installed;
    private Phase state = Phase.IDLE;
    private Problem problem = Problem.NONE;
    private int percent;
    private int session;
    /** Android's question to the user, kept for when xdesx could not show it because it was in the background. */
    private Intent confirmation;
    private Runnable listener;
    private Download download;

    private AppUpdate(android.app.Application c) {
        context = c;
        prefs = c.getSharedPreferences("update", Context.MODE_PRIVATE);
        long code = 0;
        try {
            code = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).getLongVersionCode();
        } catch (PackageManager.NameNotFoundException ignored) { }  // it is this app
        installed = code;
    }

    void setListener(Runnable l) { listener = l; }
    void removeListener(Runnable l) { if (listener == l) listener = null; }

    Phase state() { return state; }
    Problem problem() { return problem; }
    int percent() { return percent; }
    static String current() { return BuildConfig.VERSION_NAME; }

    /** The newer release's version, or null. */
    String available() {
        String latest = prefs.getString(PREF_LATEST, null);
        return installed >= FIRST_RELEASE_CODE && ReleaseTag.versionCode(latest) > installed ? ReleaseTag.version(latest) : null;
    }

    /** Some check got an answer, and the last one did not fail. */
    boolean checked() { return state == Phase.IDLE && problem != Problem.CHECK && prefs.contains(PREF_LATEST); }

    /** What the release's page says: its notes. */
    String page() { return prefs.getString(PREF_LATEST, LATEST); }

    boolean automatic() { return prefs.getBoolean(PREF_AUTO, true); }
    void setAutomatic(boolean on) { prefs.edit().putBoolean(PREF_AUTO, on).apply(); }

    /** Each release is announced once. After that it is only in the menu. */
    boolean toAnnounce() {
        String version = available();
        return automatic() && version != null && !version.equals(prefs.getString(PREF_ANNOUNCED, null));
    }
    void announced() { prefs.edit().putString(PREF_ANNOUNCED, available()).apply(); }

    /** When xdesx opens. Says nothing when it fails, the next start tries again. */
    void checkIfDue() {
        long since = System.currentTimeMillis() - prefs.getLong(PREF_CHECKED, 0);
        if (installed >= FIRST_RELEASE_CODE && automatic() && (since < 0 || since > CHECK_EVERY_MS)) check(false);
    }

    void check(boolean byUser) {
        if (state != Phase.IDLE) return;
        set(Phase.CHECKING, Problem.NONE);
        new Thread(() -> {
            String found = null;
            try {
                HttpURLConnection c = open(LATEST);
                c.setInstanceFollowRedirects(false);
                try {
                    String location = c.getHeaderField("Location");
                    if (ReleaseTag.version(location) != null) found = location;
                    else Log.w(TAG, "HTTP " + c.getResponseCode() + " leads to no release: " + location);
                } finally {
                    c.disconnect();
                }
            } catch (IOException e) {
                Log.w(TAG, "check", e);
            }
            final String latest = found;
            ui.post(() -> {
                if (latest != null) prefs.edit().putString(PREF_LATEST, latest).putLong(PREF_CHECKED, System.currentTimeMillis()).apply();
                set(Phase.IDLE, latest == null && byUser ? Problem.CHECK : Problem.NONE);
            });
        }, "xdesx-update-check").start();
    }

    /** Downloads the release into an install session, then Android asks the user. */
    void update() {
        String version = available();
        if (state == Phase.READY) { confirm(); return; }
        if (state != Phase.IDLE || version == null) return;
        percent = 0;
        download = new Download(RELEASES + "download/v" + version + "/xdesx.apk");
        set(Phase.DOWNLOADING, Problem.NONE);
        download.start();
    }

    void cancel() {
        if (download != null) download.cancel();
    }

    private void set(Phase s, Problem p) {
        state = s;
        problem = p;
        if (listener != null) listener.run();
    }

    private static HttpURLConnection open(String url) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(TIMEOUT_MS);
        c.setReadTimeout(READ_TIMEOUT_MS);
        c.setRequestProperty("User-Agent", "xdesx");  // the default one names the phone's model
        c.setRequestProperty("Accept-Encoding", "identity");
        return c;
    }

    // ponytail: 27 MB, a broken download starts again. Resume it as BuiltinLinux does if releases grow.
    private final class Download extends Thread {
        private final String url;
        private HttpURLConnection connection;
        private volatile boolean cancelled;

        Download(String url) {
            super("xdesx-update");
            this.url = url;
        }

        void cancel() {
            cancelled = true;
            // Off the main thread: closing a TLS connection writes to it
            new Thread(() -> {
                synchronized (Download.this) {
                    if (connection != null) connection.disconnect();
                }
            }, "xdesx-update-cancel").start();
        }

        @Override public void run() {
            PackageInstaller installer = context.getPackageManager().getPackageInstaller();
            int id = 0;
            boolean done = false;
            XdesxWake.on(context, XdesxWake.Reason.UPDATE);
            try {
                PackageInstaller.SessionParams params = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
                params.setAppPackageName(context.getPackageName());
                id = installer.createSession(params);
                final int created = id;
                ui.post(() -> session = created);
                try (PackageInstaller.Session s = installer.openSession(id)) {
                    transfer(s);
                    if (cancelled) return;
                    // Mutable: the installer fills in the result. It only reaches this app's own receiver
                    s.commit(PendingIntent.getBroadcast(context, id, new Intent(context, Result.class),
                        PendingIntent.FLAG_MUTABLE | PendingIntent.FLAG_UPDATE_CURRENT).getIntentSender());
                    done = true;
                }
            } catch (IOException | RuntimeException e) {
                if (!cancelled) Log.w(TAG, "download", e);
            } finally {
                XdesxWake.off(context, XdesxWake.Reason.UPDATE);
                if (!done) {
                    if (id != 0) try {
                        installer.abandonSession(id);
                    } catch (RuntimeException e) {
                        Log.w(TAG, "abandon", e);
                    }
                    ui.post(() -> set(Phase.IDLE, cancelled ? Problem.NONE : Problem.DOWNLOAD));
                }
            }
        }

        private void transfer(PackageInstaller.Session s) throws IOException {
            HttpURLConnection c = open(url);  // follows redirects, and never from https to http
            synchronized (this) {
                connection = c;
            }
            try {
                if (cancelled) return;
                if (c.getResponseCode() != 200) throw new IOException("HTTP " + c.getResponseCode());
                long total = c.getContentLengthLong(), got = 0;
                if (total <= 0) throw new IOException("no length");
                try (InputStream in = c.getInputStream(); OutputStream out = s.openWrite("xdesx.apk", 0, total)) {
                    byte[] buffer = new byte[1 << 16];
                    for (int n; !cancelled && (n = in.read(buffer)) > 0; ) {
                        out.write(buffer, 0, n);
                        int before = (int) (got * 100 / total);
                        got += n;
                        final int now = (int) (got * 100 / total);
                        if (now != before) ui.post(() -> {
                            percent = now;
                            if (state == Phase.DOWNLOADING && listener != null) listener.run();
                        });
                    }
                    if (cancelled) return;
                    if (got != total) throw new IOException("only " + got + " of " + total + " bytes");
                    s.fsync(out);
                }
            } finally {
                c.disconnect();
            }
        }
    }

    /** What the installer says. Not exported (manifest): it starts an activity it is handed. */
    public static final class Result extends BroadcastReceiver {
        @Override public void onReceive(Context c, Intent i) { get(c).onInstaller(i); }
    }

    private void onInstaller(Intent i) {
        if (i.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, 0) != session) return;
        int status = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            confirmation = i.getParcelableExtra(Intent.EXTRA_INTENT);
            set(Phase.READY, Problem.NONE);
            confirm();
            return;
        }
        // A success ends this process before it gets here
        confirmation = null;
        Log.i(TAG, "installer: " + status + " " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
        set(Phase.IDLE, status == PackageInstaller.STATUS_SUCCESS || status == PackageInstaller.STATUS_FAILURE_ABORTED ? Problem.NONE : Problem.INSTALL);
    }

    /** From the background Android may drop this without a word: the menu then still offers it. */
    private void confirm() {
        if (confirmation == null) return;
        try {
            // Clear: an earlier question that was left open, at its settings page for example, would come back instead
            context.startActivity(new Intent(confirmation).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
        } catch (RuntimeException e) {
            Log.w(TAG, "installer", e);
            confirmation = null;
            set(Phase.IDLE, Problem.INSTALL);
        }
    }
}
