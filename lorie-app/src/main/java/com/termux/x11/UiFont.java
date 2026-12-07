// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.zip.GZIPInputStream;

/**
 * The optional small-text font (owner, 7 December): Sarasa UI SC, hinted for screens, downloaded only when the user asks
 * (Settings, Appearance). Kept in xdesx's desktop (xd/share/fonts/sarasa, its fonts.conf reads it) and linked into
 * Ubuntu (/usr/local/share/fonts/xdesx, which Ubuntu's fontconfig reads; same file system, no second copy). Its state for
 * the panel: run/ui-font, "none", "busy <percent>", "ready" or "error".
 */
final class UiFont {
    private static final String TAG = "XDesX";
    private static final String BASE = "https://github.com/n2ray/xdesx/releases/download/xdesx-font-sarasa-ui-sc-1.0.44/";
    /** Each file and the SHA-256 of its unpacked TTF; gzip sizes for the progress. */
    private static final String[][] FILES = {
        {"SarasaUiSC-Regular.ttf", "d353d39e948f6f826a9db6cf86ee93a68c435fc7133c33fbf29ff9d0e2edd2c0", "12293120"},
        {"SarasaUiSC-Bold.ttf", "c147f2e5b512ea864b3b011e2e97c35d38e084c5800a48428340327bbd7f55fc", "12373567"},
    };
    private static final ExecutorService worker = Executors.newSingleThreadExecutor(r -> new Thread(r, "xdesx-ui-font"));
    private static volatile boolean busy;

    private UiFont() {}

    static File dir(Context c) { return new File(c.getFilesDir(), "xd/share/fonts/sarasa"); }
    private static File ubuntuDir(Context c) { return new File(BuiltinLinux.get(c).rootfs, "usr/local/share/fonts/xdesx"); }

    static boolean installed(Context c) {
        for (String[] f : FILES) if (!new File(dir(c), f[0]).isFile()) return false;
        return true;
    }

    /** Writes the state for the panel. */
    static void publish(Context c) {
        state(c, busy ? null : installed(c) ? "ready" : "none");
    }

    private static void state(Context c, String s) {
        if (s == null) return;
        try {
            File run = new File(c.getFilesDir(), "xd/run");
            run.mkdirs();
            File tmp = new File(run, "ui-font.tmp");
            Files.write(tmp.toPath(), s.getBytes(StandardCharsets.UTF_8));
            Files.move(tmp.toPath(), new File(run, "ui-font").toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } catch (IOException e) {
            Log.w(TAG, "ui-font state", e);
        }
    }

    static void download(Context context) {
        Context c = context.getApplicationContext();
        if (busy || installed(c)) { publish(c); return; }
        busy = true;
        state(c, "busy 0");
        worker.execute(() -> {
            File dir = dir(c);
            try {
                dir.mkdirs();
                long total = 0, done = 0;
                for (String[] f : FILES) total += Long.parseLong(f[2]);
                for (String[] f : FILES) {
                    File out = new File(dir, f[0]);
                    if (out.isFile()) { done += Long.parseLong(f[2]); continue; }
                    File part = new File(dir, f[0] + ".part");
                    MessageDigest sha = MessageDigest.getInstance("SHA-256");
                    HttpURLConnection http = (HttpURLConnection) new URL(BASE + f[0] + ".gz").openConnection();
                    http.setConnectTimeout(15000);
                    http.setReadTimeout(30000);
                    if (http.getResponseCode() != 200) throw new IOException("HTTP " + http.getResponseCode());
                    long[] counted = {done};
                    final long all = total;
                    try (InputStream raw = http.getInputStream();
                         InputStream gz = new GZIPInputStream(new InputStream() {
                             // Counts the compressed bytes for the progress
                             private int last = -1;
                             @Override public int read() throws IOException { int b = raw.read(); if (b >= 0) tick(1); return b; }
                             @Override public int read(byte[] b, int o, int n) throws IOException { int r = raw.read(b, o, n); if (r > 0) tick(r); return r; }
                             private void tick(int n) {
                                 counted[0] += n;
                                 int pct = (int) (counted[0] * 100 / all);
                                 if (pct != last) { last = pct; state(c, "busy " + Math.min(99, pct)); }
                             }
                         }, 65536);
                         OutputStream o = new FileOutputStream(part)) {
                        byte[] b = new byte[65536];
                        for (int n; (n = gz.read(b)) > 0; ) { o.write(b, 0, n); sha.update(b, 0, n); }
                    } finally {
                        http.disconnect();
                    }
                    StringBuilder hex = new StringBuilder();
                    for (byte x : sha.digest()) hex.append(String.format("%02x", x));
                    if (!hex.toString().equals(f[1])) { part.delete(); throw new IOException("checksum of " + f[0]); }
                    Files.move(part.toPath(), out.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
                    done += Long.parseLong(f[2]);
                }
                linkIntoUbuntu(c);
                busy = false;
                state(c, "ready");
                Log.i(TAG, "small-text font installed");
            } catch (Exception e) {
                Log.w(TAG, "small-text font", e);
                busy = false;
                state(c, "error");
            }
        });
    }

    static void remove(Context context) {
        Context c = context.getApplicationContext();
        if (busy) return;
        worker.execute(() -> {
            for (String[] f : FILES) {
                new File(ubuntuDir(c), f[0]).delete();
                new File(dir(c), f[0]).delete();
                new File(dir(c), f[0] + ".part").delete();
            }
            ubuntuDir(c).delete();
            dir(c).delete();
            state(c, "none");
        });
    }

    /** Hard links in Ubuntu's font folder (each start too: a reset or a new install has none). */
    static void linkIntoUbuntu(Context c) {
        if (!installed(c) || !BuiltinLinux.get(c).installed()) return;
        File to = ubuntuDir(c);
        to.mkdirs();
        for (String[] f : FILES) {
            File link = new File(to, f[0]);
            if (link.isFile()) continue;
            try {
                Os.link(new File(dir(c), f[0]).getPath(), link.getPath());
            } catch (ErrnoException e) {
                try { Files.copy(new File(dir(c), f[0]).toPath(), link.toPath()); }  // another file system: a copy
                catch (IOException copy) { Log.w(TAG, "small-text font into Ubuntu", copy); }
            }
        }
    }
}
