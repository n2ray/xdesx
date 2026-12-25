// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.os.ParcelFileDescriptor;
import android.system.Os;
import android.system.OsConstants;
import com.termux.x11.app.R;

import java.io.BufferedReader;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** App-owned lease. Never ask Linux to launch a shell process or copy an ADB credential. */
final class GuestInterface {
    private final android.app.Application app;
    private final Runnable changed;
    // Serialize publication and cleanup even if the user toggles the switch rapidly.
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private final ExecutorService updates = Executors.newSingleThreadExecutor();
    private ParcelFileDescriptor lease;
    private java.io.OutputStream catalog;
    private String permissions = "{}";

    synchronized void setApps(String json) {
        permissions = json;
        if (catalog == null) return;
        java.io.OutputStream stream = catalog;
        int token = generation;
        updates.execute(() -> {
            synchronized (this) {
                if (generation != token || catalog != stream || !permissions.equals(json)) return;
            }
            try {
                stream.write((json + "\n").getBytes(StandardCharsets.UTF_8));
                stream.flush();
            } catch (java.io.IOException closed) {
                synchronized (this) {
                    if (lease != null && generation == token) {
                        try { Os.shutdown(lease.getFileDescriptor(), OsConstants.SHUT_RDWR); }
                        catch (Exception ignored) {}
                    }
                }
            }
        });
    }
    private int generation;
    private volatile int status = R.string.ai_guest_offline;

    GuestInterface(Context app, Runnable changed) {
        this.app = (android.app.Application) app;
        this.changed = changed;
    }

    int status() { return status; }

    synchronized void enable(boolean on) {
        int token = ++generation;
        catalog = null;
        if (lease != null) {
            try { Os.shutdown(lease.getFileDescriptor(), OsConstants.SHUT_RDWR); }
            catch (Exception ignored) {}
            lease = null;
        }
        status = on ? R.string.ai_guest_starting : R.string.ai_guest_offline;
        if (on) io.execute(() -> serve(token));
    }

    private void serve(int token) {
        try {
            BuiltinLinux linux = BuiltinLinux.get(app);
            ShellActivation shell = ShellActivation.get(app);
            if (!linux.installed() || !shell.isRunning()) return;
            try (ParcelFileDescriptor fd = shell.openInterface()) {
                if (fd == null) return;
                synchronized (this) {
                    if (generation != token) return;
                    lease = fd;
                    catalog = new java.io.FileOutputStream(fd.getFileDescriptor());
                    setApps(permissions);
                }
                BufferedReader pipe = new BufferedReader(new InputStreamReader(
                        new FileInputStream(fd.getFileDescriptor()), StandardCharsets.UTF_8));
                String data = pipe.readLine();
                if (data == null || data.length() > 256) return;
                try (GuestPairing pairing = GuestPairing.publish(linux.home, data)) {
                    synchronized (this) {
                        if (generation != token) return;
                        status = R.string.ai_guest_ready;
                    }
                    changed.run();
                    // Closing the other end, the shell dying or disabling access invalidates this pairing.
                    pipe.read();
                }
            }
        } catch (Exception unavailable) {
            // Do not log the pairing or replace a separate developer connection.
        } finally {
            synchronized (this) {
                if (generation == token) {
                    lease = null;
                    catalog = null;
                    status = R.string.ai_guest_offline;
                }
            }
            changed.run();
        }
    }
}
