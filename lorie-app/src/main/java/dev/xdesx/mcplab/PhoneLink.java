// SPDX-License-Identifier: GPL-3.0-only
package dev.xdesx.mcplab;

import android.content.AttributionSource;
import android.net.Uri;
import android.os.Binder;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;

/** Only the shell worker runs here. Approval lives in the installed phone app. */
final class PhoneLink {
    private final ParcelFileDescriptor socket;
    private final DataOutputStream output;
    private final ArrayBlockingQueue<Integer> replies = new ArrayBlockingQueue<>(1);
    private volatile boolean finished, approved;

    // A shell process has no app ContentResolver. Only the API 37 worker reaches this provider.
    @android.annotation.SuppressLint("PrivateApi")
    PhoneLink(String host, String app, String query) throws Exception {
        if (android.os.Build.VERSION.SDK_INT != 37) throw new IllegalStateException();
        if (!host.equals("io.github.n2ray.xdesx") && !host.equals("io.github.n2ray.xdesx.aipreview"))
            throw new IllegalArgumentException();
        Uri uri = new Uri.Builder().scheme("content").authority(host + ".automation")
                .path("/request").appendQueryParameter("app", app).appendQueryParameter("query", query).build();
        AttributionSource source = IsolatedDisplay.shell().getAttributionSource();
        Object manager = Class.forName("android.app.ActivityManager").getMethod("getService").invoke(null);
        Object holder = Class.forName("android.app.IActivityManager")
                .getMethod("getContentProviderExternal", String.class, int.class, IBinder.class, String.class)
                .invoke(manager, uri.getAuthority(), 0, new Binder(), "xdesx-mcp");
        Object provider = holder.getClass().getField("provider").get(holder);
        socket = (ParcelFileDescriptor) Class.forName("android.content.IContentProvider")
                .getMethod("openFile", AttributionSource.class, Uri.class, String.class,
                        Class.forName("android.os.ICancellationSignal"))
                .invoke(provider, source, uri, "rw", null);
        output = new DataOutputStream(new FileOutputStream(socket.getFileDescriptor()));
        new Thread(this::watch, "xdesx-phone-revoke").start();
        while (status(0, 0) == 0) Thread.sleep(150);
        approved = true;
    }

    private void watch() {
        DataInputStream input = new DataInputStream(new FileInputStream(socket.getFileDescriptor()));
        try {
            while (true) replies.add(input.readInt());
        } catch (Exception closed) {
            // Revoke even when the desktop is idle. Binder death destroys the virtual display.
            if (!finished) {
                if (!approved) System.err.println("PHONE_DENIED");
                System.exit(1);
            }
        }
    }

    int status(int actions, int rows) throws Exception {
        output.writeInt(actions);
        output.writeInt(rows);
        Integer value = replies.poll(2, TimeUnit.SECONDS);
        if (value == null || value < 0) throw new IOException();
        return value;
    }

    void finish() throws IOException {
        finished = true;
        output.writeInt(-1);
        socket.close();
    }
}
