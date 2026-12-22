package com.termux.x11;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * What the devices xdesx joins share (INPUT.md §8, SHELF.md §0): one clipboard for now, later the shelf's files on the
 * same ground. The phone's clipboard is the clipboard; every device that takes part is an Endpoint: the Linux desktop,
 * each Mac, each receiver. A copy on any of them comes here (put) and goes to the phone and to all the others, a copy on
 * the phone (an Android app, or xdesx itself) comes here through the injector's watch (phone) and goes to all of them,
 * and a device that joins gets what is there. One switch for all, the existing clipboard_sync.
 *
 * Android lets only the focused app read the clipboard: the injector, the shell user, may read it in the background
 * and tells of each change (IInjector.watchClipboard). Without an injector xdesx hears of the phone's copies only while
 * it has the focus, through its own listener, as before.
 */
public final class ShareHub {
    private static final String TAG = "XdesxShare";
    /** As the receiver protocol's CLIPBOARD (PROTOCOL.md) and Sill's: a longer text is not shared. */
    public static final int MAX_TEXT = 256 * 1024;

    /**
     * A device that takes part. Called on the hub's own thread, never for what came from it. True when the text went
     * to a live connection: only then does the hub count it as the device's (audit: a copy queued on a dying session
     * was counted, and the device never got it when it came back).
     */
    public interface Endpoint {
        boolean clipboard(String text);
    }

    private static ShareHub instance;

    /** The hub if someone made it already (get() does), for a listener with no Context at hand. */
    static synchronized ShareHub peek() {
        return instance;
    }

    public static synchronized ShareHub get(Context c) {
        if (instance == null) instance = new ShareHub((android.app.Application)c.getApplicationContext());
        return instance;
    }

    private final android.app.Application context;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor(r -> new Thread(r, "share-hub"));
    /** A device taking part, and its lasting name ("mac:<id>", a receiver's): what it last had outlives its endpoint. */
    private static final class Joined {
        final Endpoint e;
        final String key;
        Joined(Endpoint e, String key) {
            this.e = e;
            this.key = key;
        }
    }

    private final CopyOnWriteArrayList<Joined> endpoints = new CopyOnWriteArrayList<>();
    /** Each device's name: the number of the last text it was given or gave (seq), so a device that comes back is given
     * only what is newer than what it had, never an old text over one it copied while away (audit, 17 November). */
    private final java.util.HashMap<String, Long> had = new java.util.HashMap<>();
    private long seq;
    private volatile String current;
    /** Where the current text came from; null for the phone. */
    private volatile Endpoint from;
    private volatile boolean listening;

    /** The Linux desktop: X asks LorieView when a program pastes, which answers with this when it cannot read Android's. */
    private final Endpoint x = text -> {
        ui.post(() -> {
            if (!on() || !text.equals(current)) return;
            LorieView v = DesktopInput.view();
            if (v != null) v.setComputerClipboard(text);
        });
        return true;  // X asks when it pastes, and desktopShown tells it again
    };

    private ShareHub(android.app.Application c) {
        context = c;
        endpoints.add(new Joined(x, "x"));
        // X copied: LorieView has put it on the phone already
        LorieView.onClipboardFromX = text -> take(text, x, false);
        ui.post(this::listen);
    }

    /** The clipboard_sync switch (Settings › receivers), for every device. */
    public boolean on() {
        return context.getSharedPreferences("wireless", Context.MODE_PRIVATE).getBoolean("clipboard_sync", true);
    }

    /** What the clipboard holds as far as the hub knows, null before anything. */
    public String current() {
        return current;
    }

    /** The Linux desktop came on the screen: it pastes what is there, which it may not have been told while it was away. */
    public void desktopShown() {
        final String text = current;
        if (text != null && from != x && on()) x.clipboard(text);
    }

    /**
     * A device takes part from now on, under its lasting name: it gets what is there if that is newer than what it
     * last had or gave (a device seen for the first time gets it: one clipboard).
     */
    public synchronized void join(final Endpoint e, String key) {
        for (Joined j : endpoints) if (j.e == e) return;
        Joined joined = new Joined(e, key);
        endpoints.add(joined);
        final String text = current;
        Long last = had.get(key);
        if (text == null || !on() || last != null && last >= seq) return;
        final long s = seq;
        worker.execute(() -> deliver(joined, text, s));
    }

    /** Start with copies made during this authenticated screen-sharing connection. */
    public synchronized void joinScreen(Endpoint e, String key) {
        endpoints.add(new Joined(e, key));
    }

    private void deliver(Joined joined, String text, long s) {
        // A slow peer can keep this queued past leave(), even through a rejoin with the same key.
        if (!on() || !endpoints.contains(joined)) return;
        try {
            if (joined.e.clipboard(text)) gave(joined.key, s);
        } catch (RuntimeException ex) {
            Log.w(TAG, "clipboard to a device", ex);
        }
    }

    private synchronized void gave(String key, long s) {
        Long last = had.get(key);
        if (last == null || last < s) had.put(key, s);
    }

    public synchronized void leave(Endpoint e) {
        for (Joined j : endpoints) if (j.e == e) endpoints.remove(j);
        if (from == e) from = null;
    }

    /** A device copied this: to the phone and to every other device. */
    public void put(String text, Endpoint origin) {
        take(text, origin, true);
    }

    /** The phone's clipboard changed (the injector's watch, or xdesx's own listener while focused). */
    void phone(String text) {
        take(text, null, false);
    }

    /** One at a time, so what current says and the order the devices are told in are the same (callers: binder,
     * JNI, network and UI threads). */
    private synchronized void take(String text, Endpoint origin, boolean toPhone) {
        if (text == null || text.isEmpty() || text.length() > MAX_TEXT || !on()) return;
        // The same text again: the phone's echo of what a device put there, or a device sending it back
        if (text.equals(current)) return;
        seq++;
        current = text;
        from = origin;
        final java.util.ArrayList<Joined> to = new java.util.ArrayList<>();
        boolean screenCopy = false;
        for (Joined j : endpoints) if (j.e == origin && j.key.startsWith("screen:")) screenCopy = true;
        for (Joined j : endpoints) {
            if (j.e == origin) had.put(j.key, seq);  // the origin has it; the others once it reached them (deliver)
            else if (!screenCopy || !j.key.startsWith("screen:")) to.add(j);
        }
        if (toPhone) writePhone(text);
        final long s = seq;
        worker.execute(() -> {
            for (Joined j : to) deliver(j, text, s);
        });
    }

    /** Through the injector when there is one (as the receivers did), else as xdesx itself, which Android lets write. */
    private void writePhone(final String text) {
        worker.execute(() -> {
            if (!on() || !text.equals(current) || AppSession.get(context).setClipboardText(text)) return;
            ui.post(() -> {
                if (!on() || !text.equals(current)) return;
                try {
                    context.getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("xdesx", text));
                } catch (RuntimeException e) {
                    Log.w(TAG, "clipboard", e);
                }
            });
        });
    }

    /** xdesx's own listener: Android calls it only while xdesx has the focus, and then xdesx may read the clipboard. */
    private void listen() {
        if (listening) return;
        listening = true;
        final ClipboardManager cm = context.getSystemService(ClipboardManager.class);
        cm.addPrimaryClipChangedListener(() -> {
            if (!on()) return;
            try {
                ClipData d = cm.getPrimaryClip();
                if (d == null || d.getItemCount() == 0) return;
                CharSequence t = d.getItemAt(0).getText();
                if (t != null && !ShellClipboard.sensitive(d)) phone(t.toString());
            } catch (RuntimeException e) {
                Log.d(TAG, "clipboard", e);
            }
        });
    }
}
