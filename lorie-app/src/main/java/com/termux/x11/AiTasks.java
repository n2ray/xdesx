// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.app.KeyguardManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import com.termux.x11.app.R;

import java.util.ArrayList;
import java.util.List;
import java.util.Set;
import java.util.LinkedHashMap;
import java.util.HashSet;
import java.util.Map;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;

/** Phone-owned grants. Only the local UI can enable, approve or resume a task. */
final class AiTasks {
    private static AiTasks instance;
    static synchronized AiTasks get(Context context) {
        if (instance == null) instance = new AiTasks(context.getApplicationContext());
        return instance;
    }

    static final class Task {
        final String app, label, identity;
        String query;
        final ParcelFileDescriptor peer;
        long until = SystemClock.elapsedRealtime() + 45000;
        boolean approved, paused;
        int actions, rows, epoch, result;
        Task(Entry target, String query, ParcelFileDescriptor peer) {
            app = target.pkg;
            label = target.label;
            identity = target.identity;
            this.query = query;
            this.peer = peer;
        }
        int status() {
            if (result != 0) return result;
            return !approved ? R.string.ai_pending : paused ? R.string.ai_paused : R.string.ai_running;
        }
    }

    private final android.app.Application app;
    private final android.content.SharedPreferences choices;
    private final GuestInterface guest;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final List<Task> history = new ArrayList<>();
    private boolean enabled, trusted;
    private long policyVersion;

    synchronized long policyVersion() { return policyVersion; }
    synchronized boolean trusted() { return trusted; }

    synchronized void trust(long version) {
        if (version != policyVersion || !enabled || !unlocked() || selected.isEmpty() ||
                current != null || guestStatus() != R.string.ai_guest_ready) return;
        trusted = true;
        changed();
    }

    synchronized void resetTrust() {
        policyVersion++;
        trusted = false;
        changed();
    }

    synchronized void revokeAll() {
        selected.clear();
        save();
        publish();
        changed();
    }
    private final Map<String, Entry> catalog = new LinkedHashMap<>();
    private final Set<String> selected;
    private boolean scanning, loaded;

    static final class Entry {
        final String pkg, label, identity;
        Entry(AppCatalog.App item, String identity) {
            pkg = item.packageName;
            label = item.label.replaceAll("[\\p{Cc}\\p{Cf}]", "").trim();
            this.identity = identity;
        }
    }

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
                            "io.github.n2ray.xdesx".equals(pkg) || "io.github.n2ray.xdesx.aipreview".equals(pkg) ||
                            !dev.xdesx.mcplab.PlatformPackage.valid(pkg)) continue;
                    String stamp = identity(pkg);
                    if (stamp != null) fresh.put(pkg, new Entry(item, stamp));
                }
            } catch (RuntimeException unavailable) {
                synchronized (this) { scanning = false; }
                changed();
                return;
            }
            synchronized (this) {
                catalog.clear();
                catalog.putAll(fresh);
                loaded = true;
                scanning = false;
                Set<String> installed = new HashSet<>();
                for (Entry entry : catalog.values()) installed.add(entry.identity);
                if (selected.retainAll(installed)) save();
                publish();
            }
            changed();
        }, "xdesx-platform-catalog").start();
    }

    synchronized boolean loading() { return scanning && !loaded; }
    synchronized List<Entry> apps() { return new ArrayList<>(catalog.values()); }
    synchronized int selectedCount() { return selected.size(); }

    private void save() {
        resetTrust();
        choices.edit().putStringSet("selected", new HashSet<>(selected)).apply();
    }

    private void publish() {
        if (current != null && !selected.contains(current.identity)) finish(current, R.string.ai_stopped);
        Map<String,String> permitted = new LinkedHashMap<>();
        for (Entry entry : catalog.values())
            if (selected.contains(entry.identity)) permitted.put(entry.pkg, entry.label);
        guest.setApps(new org.json.JSONObject(permitted).toString());
    }
    private Task current;
    private Runnable listener;
    private final Runnable expire = () -> {
        synchronized (this) { valid(); }
    };

    private AiTasks(Context context) {
        app = (android.app.Application) context;
        choices = app.getSharedPreferences("open_platform_apps", Context.MODE_PRIVATE);
        selected = new HashSet<>(choices.getStringSet("selected", java.util.Collections.emptySet()));
        guest = new GuestInterface(context, this::changed);
        IntentFilter filter = new IntentFilter(Intent.ACTION_SCREEN_OFF);
        filter.addAction(Intent.ACTION_USER_BACKGROUND);
        BroadcastReceiver lock = new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) { enable(false); }
        };
        if (Build.VERSION.SDK_INT >= 33) app.registerReceiver(lock, filter, Context.RECEIVER_NOT_EXPORTED);
        else app.registerReceiver(lock, filter);
    }

    synchronized void listen(Runnable callback) { listener = callback; }
    synchronized void forget(Runnable callback) { if (listener == callback) listener = null; }
    int guestStatus() { return guest.status(); }
    synchronized boolean enabled() { return enabled; }
    synchronized boolean allowed(Entry target) { return selected.contains(target.identity); }
    synchronized Task current() { return current; }
    synchronized List<Task> history() { return new ArrayList<>(history); }
    synchronized void clear() { history.clear(); changed(); }

    private boolean unlocked() {
        return app.getSystemService(android.os.PowerManager.class).isInteractive()
            && !app.getSystemService(KeyguardManager.class).isKeyguardLocked();
    }

    synchronized void enable(boolean on) {
        boolean next = on && unlocked() && Build.VERSION.SDK_INT == 37;
        if (next && !enabled) refreshApps();
        if (next != enabled) guest.enable(next);
        enabled = next;
        if (!enabled) {
            resetTrust();
            if (current != null) finish(current, R.string.ai_stopped);
        }
        changed();
    }

    synchronized void setAllowed(List<Entry> apps, boolean allow) {
        for (Entry entry : apps) {
            Entry live = catalog.get(entry.pkg);
            if (live == null || !entry.identity.equals(live.identity)) continue;
            if (allow) selected.add(entry.identity);
            else selected.remove(entry.identity);
        }
        save();
        publish();
        changed();
    }

    synchronized Task request(String target, String query, ParcelFileDescriptor peer) {
        Entry entry = catalog.get(target);
        if (current != null || !enabled || !unlocked() || entry == null ||
                !allowed(entry) || !entry.identity.equals(identity(target))) return null;
        current = new Task(entry, query, peer);
        if (trusted) approve(current);
        else ui.postDelayed(expire, 45001);
        changed();
        return current;
    }

    private boolean valid() {
        if (current == null) return false;
        if (!unlocked() || !current.identity.equals(identity(current.app)) || SystemClock.elapsedRealtime() >= current.until) {
            finish(current, R.string.ai_expired);
            return false;
        }
        return true;
    }

    synchronized void approve(Task t) {
        if (t != current || !valid() || t.approved) return;
        t.approved = true;
        t.until = SystemClock.elapsedRealtime() + 240000;
        ui.removeCallbacks(expire);
        ui.postDelayed(expire, 240001);
        changed();
    }

    synchronized void pause(Task t, boolean paused) {
        if (t != current || !valid() || !t.approved) return;
        t.paused = paused;
        t.epoch++;
        changed();
    }

    synchronized int progress(Task t, int actions, int rows) {
        if (t != current || !valid()) return -1;
        if (!t.approved) return 0;
        if (actions > t.actions || rows > t.rows) {
            t.actions = Math.max(actions, t.actions);
            t.rows = Math.max(rows, t.rows);
            changed();
        }
        return t.paused ? 1 : 2 + t.epoch;
    }

    synchronized void finish(Task t, int result) {
        if (t == null || t != current) return;
        current = null;
        if (result != R.string.ai_finished) resetTrust();
        ui.removeCallbacks(expire);
        t.result = result;
        t.query = "";
        history.add(0, t);
        if (history.size() > 5) history.remove(history.size() - 1);
        try { Os.shutdown(t.peer.getFileDescriptor(), OsConstants.SHUT_RDWR); } catch (Exception ignored) {}
        try { t.peer.close(); } catch (Exception ignored) {}
        changed();
    }

    static final String OPEN_TASK = "com.termux.x11.OPEN_AI_TASK";
    private static final String CHANNEL = "ai_tasks";
    private static final int NOTICE = 13001;
    private Task notified;
    private int notifiedStatus;

    /** No keyword, comments or approval action on the lock screen or in notification history. */
    private void updateNotice() {
        Task t = current();
        int status = t == null ? 0 : t.status();
        if (t == notified && status == notifiedStatus) return;
        notified = t;
        notifiedStatus = status;
        NotificationManager manager = app.getSystemService(NotificationManager.class);
        if (t == null) {
            manager.cancel(NOTICE);
            return;
        }
        if (!manager.areNotificationsEnabled()) return;
        NotificationChannel channel = new NotificationChannel(CHANNEL, app.getString(R.string.ai_title),
                NotificationManager.IMPORTANCE_LOW);
        channel.setLockscreenVisibility(Notification.VISIBILITY_SECRET);
        manager.createNotificationChannel(channel);
        Intent open = new Intent(app, XdesxActivity.class).setAction(OPEN_TASK);
        PendingIntent tap = PendingIntent.getActivity(app, NOTICE, open,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification notification = new Notification.Builder(app, CHANNEL)
                .setSmallIcon(R.drawable.xdesx_notification)
                .setContentTitle(app.getString(R.string.ai_title))
                .setContentText(app.getString(R.string.ai_request, t.label, app.getString(status)))
                .setContentIntent(tap).setVisibility(Notification.VISIBILITY_SECRET)
                .setOnlyAlertOnce(true).setOngoing(true)
                .setTimeoutAfter(Math.max(1, t.until - SystemClock.elapsedRealtime())).build();
        try { manager.notify(NOTICE, notification); }
        catch (SecurityException ignored) { /* Notification access is optional. */ }
    }

    private void changed() {
        ui.post(() -> {
            Runnable callback;
            synchronized (this) { callback = listener; }
            if (callback != null) callback.run();
            updateNotice();
        });
    }
}
