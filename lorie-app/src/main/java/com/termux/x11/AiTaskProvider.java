// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.net.Uri;
import android.os.Binder;
import android.os.ParcelFileDescriptor;
import com.termux.x11.app.R;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;

/** One socket per approval. There is deliberately no command to grant access here. */
public final class AiTaskProvider extends ContentProvider {
    @Override public boolean onCreate() { return true; }

    @Override public synchronized ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (Binder.getCallingUid() != 2000 || !"rw".equals(mode) || !"/request".equals(uri.getPath()))
            throw new FileNotFoundException();
        String app = uri.getQueryParameter("app"), query = uri.getQueryParameter("query");
        if (!dev.xdesx.mcplab.PlatformPackage.valid(app) || query == null
                || (!query.isEmpty() && (!dev.xdesx.mcplab.PlatformPackage.hasSearch(app) || query.trim().isEmpty()))
                || query.length() > 64 || query.matches("(?s).*[\\p{Cc}\\p{Cf}].*")) throw new FileNotFoundException();
        AiTasks tasks = AiTasks.get(getContext());
        try {
            ParcelFileDescriptor[] sockets = ParcelFileDescriptor.createSocketPair();
            AiTasks.Task task = tasks.request(app, query, sockets[0]);
            if (task == null) {
                sockets[0].close();
                sockets[1].close();
                throw new FileNotFoundException();
            }
            new Thread(() -> handle(tasks, task), "xdesx-ai-grant").start();
            return sockets[1];
        } catch (IOException e) { throw new FileNotFoundException(); }
    }

    private static void handle(AiTasks tasks, AiTasks.Task task) {
        int result = R.string.ai_disconnected;
        try (ParcelFileDescriptor fd = task.peer) {
            DataInputStream input = new DataInputStream(new FileInputStream(fd.getFileDescriptor()));
            DataOutputStream output = new DataOutputStream(new FileOutputStream(fd.getFileDescriptor()));
            while (true) {
                int actions = input.readInt();
                if (actions == -1) { result = R.string.ai_finished; break; }
                int rows = input.readInt();
                if (actions < 0 || actions > 80 || rows < 0 || rows > 10000) break;
                int status = tasks.progress(task, actions, rows);
                if (status < 0) break;
                output.writeInt(status);
            }
        } catch (IOException ignored) {
            // The shell process and the app can each revoke by closing their endpoint.
        } finally { tasks.finish(task, result); }
    }

    @Override public Cursor query(Uri u, String[] p, String s, String[] a, String o) { return null; }
    @Override public String getType(Uri u) { return null; }
    @Override public Uri insert(Uri u, ContentValues v) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri u, String s, String[] a) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { throw new UnsupportedOperationException(); }
}
