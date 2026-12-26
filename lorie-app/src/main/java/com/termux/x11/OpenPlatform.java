// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.app.Application;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.system.Os;
import android.system.OsConstants;

import com.termux.x11.app.R;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;

/** The link between the built-in Ubuntu and Android, which the user switches on, and the apps agents may work over it.
 *  An empty list only means no Android app: the link still opens Linux files on the desktop.
 *  The other end is OpenInterface in the shell service, which ends every session when this process ends. */
final class OpenPlatform {
    private static OpenPlatform instance;
    static synchronized OpenPlatform get(Context context) {
        if (instance == null) instance = new OpenPlatform((Application) context.getApplicationContext());
        return instance;
    }

    /** An app as it is installed now. Its identity changes when it is removed and installed again. */
    static final class Entry {
        final String pkg, label;
        private final String identity;
        Entry(AppCatalog.App item, String identity) {
            pkg = item.packageName;
            label = item.label.replaceAll("[\\p{Cc}\\p{Cf}]", "").trim();
            this.identity = identity;
        }
    }

    static final String SHOW = "com.termux.x11.OPEN_PLATFORM";
    private static final String STOP = "com.termux.x11.STOP_PLATFORM_SESSION", CHANNEL = "ai_tasks", FILES = "ai_files";
    private static final int NOTICE = 13001, FILE_NOTICE = 13002, RETRY_MS = 5000;

    private final Application app;
    private final SharedPreferences choices;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Map<String, Entry> catalog = new LinkedHashMap<>();
    private final Set<String> selected;
    private boolean enabled, scanning, loaded, ready;
    private ParcelFileDescriptor link;
    private Entry current;
    private Runnable listener;

    private OpenPlatform(Application app) {
        this.app = app;
        choices = app.getSharedPreferences("open_platform_apps", Context.MODE_PRIVATE);
        selected = new HashSet<>(choices.getStringSet("selected", Collections.emptySet()));
        if (Build.VERSION.SDK_INT != 37) return;
        app.registerReceiver(new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) { stop(); }
        }, new IntentFilter(STOP), Context.RECEIVER_NOT_EXPORTED);
        enabled = choices.getBoolean("enabled", false);
        if (enabled) refreshApps();
        Thread thread = new Thread(this::run, "xdesx-platform");
        thread.setDaemon(true);
        thread.start();
    }

    // ---- for the menu

    synchronized void listen(Runnable callback) { listener = callback; }
    synchronized void forget(Runnable callback) { if (listener == callback) listener = null; }
    synchronized Entry current() { return current; }
    synchronized boolean enabled() { return enabled; }
    synchronized boolean ready() { return ready; }
    synchronized boolean loading() { return !loaded; }
    synchronized int selectedCount() { return selected.size(); }
    synchronized boolean allowed(Entry app) { return selected.contains(app.identity); }
    synchronized List<Entry> apps() { return new ArrayList<>(catalog.values()); }

    synchronized void enable(boolean on) {
        if (enabled == on) return;
        enabled = on;
        choices.edit().putBoolean("enabled", on).apply();
        if (on && !loaded) refreshApps();
        publish();
        changed();
    }

    synchronized void allow(Entry app, boolean on) {
        if (on ? selected.add(app.identity) : selected.remove(app.identity)) save();
    }

    synchronized void clear() {
        selected.clear();
        save();
    }

    synchronized void stop() {
        if (current == null) return;
        try { send(new JSONObject().put("stop", true)); }
        catch (JSONException impossible) { throw new IllegalStateException(impossible); }
        ended();
    }

    private void save() {
        choices.edit().putStringSet("selected", new HashSet<>(selected)).apply();
        publish();
        changed();
    }

    private void changed() {
        ui.post(() -> {
            Runnable callback;
            synchronized (this) { callback = listener; }
            if (callback != null) callback.run();
            notice();
        });
    }

    // ---- the apps

    private String identity(String pkg) {
        try {
            PackageInfo info = app.getPackageManager().getPackageInfo(pkg, 0);
            if (info.applicationInfo == null || !info.applicationInfo.enabled ||
                    info.applicationInfo.uid < 10000 || info.applicationInfo.uid >= 100000) return null;
            return pkg + ":" + info.applicationInfo.uid + ":" + info.firstInstallTime;
        } catch (PackageManager.NameNotFoundException | SecurityException missing) {
            return null;
        }
    }

    synchronized void refreshApps() {
        if (scanning) return;
        scanning = true;
        new Thread(() -> {
            Map<String, Entry> fresh = new LinkedHashMap<>();
            try {
                for (AppCatalog.App item : AppCatalog.get(app).scan()) {
                    String pkg = item.packageName;
                    if (item.inOtherProfile() || fresh.containsKey(pkg) || app.getPackageName().equals(pkg) ||
                            pkg.startsWith("io.github.n2ray.xdesx") || !dev.xdesx.mcplab.PlatformPackage.valid(pkg)) continue;
                    String stamp = identity(pkg);
                    if (stamp != null) fresh.put(pkg, new Entry(item, stamp));
                }
            } catch (RuntimeException unavailable) {
                android.util.Log.w("XdesxOpen", "app list", unavailable);
            }
            synchronized (this) {
                scanning = false;
                if (!fresh.isEmpty()) {
                    catalog.clear();
                    // Those allowed first. A switch does not move its row, the next look at the list does.
                    for (Entry entry : fresh.values()) if (allowed(entry)) catalog.put(entry.pkg, entry);
                    for (Entry entry : fresh.values()) catalog.putIfAbsent(entry.pkg, entry);
                    loaded = true;
                    Set<String> installed = new HashSet<>();
                    for (Entry entry : fresh.values()) installed.add(entry.identity);
                    if (selected.retainAll(installed)) save();
                    else publish();
                }
            }
            changed();
        }, "xdesx-platform-catalog").start();
    }

    /** Tells the link and its thread that the switch or the list changed. */
    private synchronized void publish() {
        if (current != null && !(enabled && allowed(current))) ended();
        if (link != null) {
            if (!wanted()) cut();
            else send(list());
        }
        notifyAll();
    }

    private boolean wanted() { return enabled && loaded; }

    private JSONObject list() {
        Map<String, String> permitted = new LinkedHashMap<>();
        for (Entry entry : catalog.values()) if (allowed(entry)) permitted.put(entry.pkg, entry.label);
        return new JSONObject(Collections.singletonMap("apps", new JSONObject(permitted)));
    }

    // ---- the link

    private synchronized void send(JSONObject line) {
        if (link == null) return;
        try {
            // Not closed: the descriptor is the link's
            new FileOutputStream(link.getFileDescriptor()).write((line + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException gone) { cut(); }
    }

    private synchronized void cut() {
        try { Os.shutdown(link.getFileDescriptor(), OsConstants.SHUT_RDWR); }
        catch (android.system.ErrnoException gone) { /* its reader sees the end anyway */ }
    }

    private synchronized void ended() {
        if (current == null) return;
        current = null;
        changed();
    }

    private void run() {
        while (true) {
            try {
                waitForUser();
                serve();
            } catch (InterruptedException stopped) {
                return;
            } catch (Exception lost) {
                // No message: it could quote the pairing
                android.util.Log.w("XdesxOpen", "link: " + lost.getClass().getName());
            }
            synchronized (this) {
                link = null;
                ready = false;
                ended();
            }
            changed();
            // Ubuntu or the shell service may not be up yet. ponytail: polls, listeners when a wake-up matters
            try { synchronized (this) { if (enabled) wait(RETRY_MS); } }
            catch (InterruptedException stopped) { return; }
        }
    }

    /** While the switch is off the pairing file says so: the command can tell that from a phone it cannot reach. */
    private void waitForUser() throws InterruptedException, IOException {
        GuestPairing off = null;
        BuiltinLinux linux = BuiltinLinux.get(app);
        if (!enabled() && linux.installed()) {
            try { off = GuestPairing.publish(linux.home, "{\"off\":true}"); }
            catch (IOException untold) { android.util.Log.w("XdesxOpen", "off: " + untold.getClass().getName()); }
        }
        synchronized (this) { while (!enabled) wait(); }
        if (off != null) off.close();
        synchronized (this) { while (enabled && !loaded) wait(); }
    }

    private void serve() throws IOException, JSONException, android.os.RemoteException {
        BuiltinLinux linux = BuiltinLinux.get(app);
        ShellActivation shell = ShellActivation.get(app);
        if (!linux.installed() || !shell.isRunning()) return;
        try (ParcelFileDescriptor fd = shell.openInterface()) {
            if (fd == null) return;
            GuestPairing pairing = null;
            try {
                synchronized (this) {
                    if (!wanted()) return;
                    link = fd;
                    send(list());
                }
                BufferedReader lines = new BufferedReader(new InputStreamReader(
                        new FileInputStream(fd.getFileDescriptor()), StandardCharsets.UTF_8));
                for (String line; (line = lines.readLine()) != null; ) {
                    JSONObject told = new JSONObject(line);
                    if (told.has("port")) {
                        pairing = GuestPairing.publish(linux.home, line);
                        synchronized (this) { ready = true; }
                        changed();
                    } else if (told.has("ended")) ended();
                    else if (told.has("ask")) send(answer(told).put("id", told.getInt("id")));
                }
            } finally {
                // Before the descriptor closes: the menu may be sending at this moment
                synchronized (this) { link = null; }
                if (pairing != null) pairing.close();
            }
        }
    }

    private JSONObject answer(JSONObject asked) throws JSONException {
        String failure = "PHONE_FAILED";
        try {
            switch (asked.getString("ask")) {
                case "open": return open(asked.getString("app"));
                case "show":
                    failure = onDesktop(desktop -> XdesxActivity.showPlatformApp(desktop, asked.optString("app"),
                            asked.optInt("width"), asked.optInt("height"), asked.optBoolean("quiet")));
                    break;
                case "file":
                    String path = asked.optString("path");
                    failure = onDesktop(desktop -> XdesxActivity.openLinuxFile(desktop, path, asked.optBoolean("quiet")));
                    if (XdesxActivity.USER_TYPING.equals(failure) && offer(path))
                        return new JSONObject().put("ok", true).put("waiting", true);
                    break;
            }
        } catch (Exception e) {
            android.util.Log.w("XdesxOpen", "answer: " + e.getClass().getName());
        }
        return failure == null ? new JSONObject().put("ok", true) : new JSONObject().put("error", failure);
    }

    private JSONObject open(String pkg) throws Exception {
        synchronized (this) {
            Entry entry = catalog.get(pkg);
            if (entry == null || !allowed(entry) || !entry.identity.equals(identity(pkg)))
                return new JSONObject().put("error", "APP_NOT_ALLOWED");
        }
        // As large as a phone, and as dense and never larger than on the desktop, so that "show" changes neither.
        int dpi = XdesxWindow.appDpi(app, pkg, Math.round(160 * ((XdesxApp) app).desktopScale() / 100f));
        int width = Math.round(420 * dpi / 160f), height = Math.round(800 * dpi / 160f);
        int[] desk = onDesktop(XdesxActivity::desktopSize);
        int[] kept = onDesktop(desktop -> XdesxActivity.keptSize(desktop, pkg));
        if (kept != null) { // the window will get this size, and some apps start over when theirs changes
            width = kept[0];
            height = kept[1];
        } else if (desk != null) {
            width = Math.min(width, desk[0] * 9 / 10) & ~1;
            height = Math.min(height, desk[1] * 8 / 10) & ~1;
        }
        synchronized (this) {
            current = catalog.get(pkg);
        }
        changed();
        return new JSONObject().put("width", width).put("height", height).put("dpi", dpi);
    }

    private interface OnDesktop<T> { T run(XdesxActivity desktop) throws Exception; }

    /** On the main thread, which owns the desktop. The desktop is null when there is none. */
    private <T> T onDesktop(OnDesktop<T> what) throws Exception {
        FutureTask<T> task = new FutureTask<>(() -> what.run(((XdesxApp) app).desktopController));
        ui.post(task);
        return task.get(10, TimeUnit.SECONDS);
    }

    // ---- files for a user who is typing: many editors open one as a tab of the window in use, so the user says when

    static final String OPEN = "com.termux.x11.OPEN_PLATFORM_FILES";
    private final Set<String> waiting = new java.util.LinkedHashSet<>();

    private synchronized boolean offer(String path) {
        NotificationManager manager = app.getSystemService(NotificationManager.class);
        NotificationChannel channel = new NotificationChannel(FILES, app.getString(R.string.ai_file_title),
                NotificationManager.IMPORTANCE_HIGH);
        channel.setSound(null, null);
        channel.setLockscreenVisibility(Notification.VISIBILITY_SECRET);
        manager.createNotificationChannel(channel);
        if (!manager.areNotificationsEnabled()
                || manager.getNotificationChannel(FILES).getImportance() == NotificationManager.IMPORTANCE_NONE) return false;
        if (java.util.Arrays.stream(manager.getActiveNotifications()).noneMatch(shown -> shown.getId() == FILE_NOTICE))
            waiting.clear(); // the user swiped it away
        waiting.add(path);
        List<String> names = new ArrayList<>();
        for (String file : waiting) names.add(file.substring(file.lastIndexOf('/') + 1));
        // Without the paths: other apps can send this intent too
        PendingIntent open = PendingIntent.getActivity(app, FILE_NOTICE, new Intent(app, XdesxActivity.class).setAction(OPEN),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        try {
            manager.notify(FILE_NOTICE, new Notification.Builder(app, FILES)
                    .setSmallIcon(R.drawable.xdesx_notification)
                    .setContentTitle(app.getString(R.string.ai_file_title))
                    .setContentText(app.getString(R.string.ai_file_open, String.join(", ", names)))
                    .setContentIntent(open).setAutoCancel(true).setVisibility(Notification.VISIBILITY_SECRET).build());
            return true;
        } catch (SecurityException refused) {
            waiting.remove(path);
            return false;
        }
    }

    /** The notification was tapped. On the main thread. */
    void openWaiting(XdesxActivity desktop) {
        List<String> files;
        synchronized (this) {
            files = new ArrayList<>(waiting);
            waiting.clear();
        }
        for (String path : files) // the desktop may have ended meanwhile: the tap starts it, and the next one opens the file
            if (XdesxActivity.openLinuxFile(desktop, path, false) != null) offer(path);
    }

    // ---- the notification while an agent works

    private void notice() {
        Entry entry = current();
        NotificationManager manager = app.getSystemService(NotificationManager.class);
        if (entry == null) { manager.cancel(NOTICE); return; }
        if (!manager.areNotificationsEnabled()) return;
        NotificationChannel channel = new NotificationChannel(CHANNEL, app.getString(R.string.ai_title),
                NotificationManager.IMPORTANCE_LOW);
        channel.setLockscreenVisibility(Notification.VISIBILITY_SECRET);
        manager.createNotificationChannel(channel);
        PendingIntent open = PendingIntent.getActivity(app, NOTICE, new Intent(app, XdesxActivity.class).setAction(SHOW),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        PendingIntent stop = PendingIntent.getBroadcast(app, NOTICE, new Intent(STOP).setPackage(app.getPackageName()),
                PendingIntent.FLAG_IMMUTABLE);
        try {
            manager.notify(NOTICE, new Notification.Builder(app, CHANNEL)
                    .setSmallIcon(R.drawable.xdesx_notification)
                    .setContentTitle(app.getString(R.string.ai_title))
                    .setContentText(app.getString(R.string.ai_running, entry.label))
                    .setContentIntent(open).setVisibility(Notification.VISIBILITY_SECRET)
                    .addAction(new Notification.Action.Builder(null, app.getString(R.string.ai_stop), stop).build())
                    .setOnlyAlertOnce(true).setOngoing(true).build());
        } catch (SecurityException refused) { /* notifications are the user's choice */ }
    }
}
