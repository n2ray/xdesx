// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Environment;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.util.Log;
import android.provider.Settings;
import android.widget.Toast;
import com.termux.x11.app.R;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.charset.StandardCharsets;
import java.nio.file.StandardCopyOption;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;
import java.util.TreeMap;
import java.util.List;

/** Storage remains owned by Android. Burrow maps it for the lifetime of each new guest process tree. */
final class PhoneStorage {
    static boolean bind(List<String> cmd, File rootfs) {
        if (!Environment.isExternalStorageManager() ||
                !Environment.MEDIA_MOUNTED.equals(Environment.getExternalStorageState())) return false;
        File shared = Environment.getExternalStorageDirectory();
        File target = new File(rootfs, "mnt/phone");
        if (!shared.isDirectory() || !(target.isDirectory() || target.mkdirs())) return false;
        cmd.add("-b");
        cmd.add(shared.getAbsolutePath() + ":/mnt/phone");
        return true;
    }

    private static final String VOLUMES = "/mnt/.android-storage";
    private static final String REMOVABLE = "/mnt/usb";

    private final Context context;
    private final StorageManager manager;
    private final File index;

    PhoneStorage(Context context, File base) {
        this.context = context;
        manager = context.getSystemService(StorageManager.class);
        index = new File(base, "removable-volumes");
        manager.registerStorageVolumeCallback(context.getMainExecutor(), new StorageManager.StorageVolumeCallback() {
            @Override public void onStateChanged(StorageVolume volume) { refresh(); }
        });
    }

    // Burrow's bindings are fixed when a session starts. Android's /storage directory and
    // this index persist across insertions. Follow the index links in the guest namespace.
    boolean bindRemovable(List<String> cmd, File rootfs) {
        if (!Environment.isExternalStorageManager()) return false;
        refresh();
        File volumes = new File(rootfs, "mnt/.android-storage");
        File removable = new File(rootfs, "mnt/usb");
        if (!index.isDirectory() || !(volumes.isDirectory() || volumes.mkdirs()) ||
                !(removable.isDirectory() || removable.mkdirs())) return false;
        cmd.add("-b");
        cmd.add("/storage:" + VOLUMES);
        cmd.add("-B");
        cmd.add(index.getPath() + ":" + REMOVABLE);
        return true;
    }

    private synchronized void refresh() {
        if (!index.isDirectory() && !index.mkdirs()) return;
        Map<String,String> labels = new TreeMap<>();
        if (Environment.isExternalStorageManager()) {
            for (StorageVolume volume : manager.getStorageVolumes()) {
                File dir = volume.getDirectory();
                String state = volume.getState();
                if (volume.isPrimary() || !volume.isRemovable() || dir == null ||
                        !"/storage".equals(dir.getParent()) ||
                        !(Environment.MEDIA_MOUNTED.equals(state) || Environment.MEDIA_MOUNTED_READ_ONLY.equals(state))) continue;
                String label = volume.getDescription(context);
                label = label == null ? "" : label.replaceAll("[/\\p{Cntrl}\\p{Cf}]", "_").trim();
                if (label.isEmpty() || label.startsWith(".") || label.equalsIgnoreCase(dir.getName()))
                    label = context.getString(R.string.xu_removable_drive);
                // Leave room for a suffix and stay within the filesystem's UTF-8 name limit.
                labels.put(dir.getName(), label.substring(0, label.offsetByCodePoints(0,
                        Math.min(50, label.codePointCount(0, label.length())))));
            }
        }
        Map<String,String> links = new HashMap<>();
        Map<String,Integer> counts = new HashMap<>();
        for (String id : labels.keySet()) {
            links.put(id, id);
            counts.merge(labels.get(id), 1, Integer::sum);
        }
        for (Map.Entry<String,String> item : labels.entrySet()) {
            String id = item.getKey(), label = item.getValue();
            String name = label;
            if (counts.get(label) > 1 || links.containsKey(name)) name = label + " (" + id + ")";
            while (links.containsKey(name)) name += "_";
            links.put(name, id);
        }
        try {
            File[] entries = index.listFiles();
            if (entries == null) return;
            for (File entry : entries) {
                Path link = entry.toPath();
                if (!Files.isSymbolicLink(link)) continue;
                Path target = Files.readSymbolicLink(link);
                if (Paths.get(VOLUMES).equals(target.getParent()) &&
                        !target.getFileName().toString().equals(links.get(entry.getName())))
                    Files.deleteIfExists(link);
            }
            for (Map.Entry<String,String> item : links.entrySet()) {
                Path link = new File(index, item.getKey()).toPath();
                if (!Files.exists(link, java.nio.file.LinkOption.NOFOLLOW_LINKS))
                    Files.createSymbolicLink(link, Paths.get(VOLUMES, item.getValue()));
            }
            // GTK hides the stable aliases from normal listings. Scripts and saved
            // paths can still open /mnt/usb/<UUID> after the volume is renamed.
            Path hidden = new File(index, ".hidden").toPath();
            byte[] names = android.text.TextUtils.join("\n", labels.keySet()).getBytes(StandardCharsets.UTF_8);
            if (!Files.isRegularFile(hidden, java.nio.file.LinkOption.NOFOLLOW_LINKS) ||
                    !Arrays.equals(names, Files.readAllBytes(hidden))) {
                Path tmp = Files.createTempFile(index.toPath(), ".hidden-", ".tmp");
                try {
                    Files.write(tmp, names);
                    Files.move(tmp, hidden, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
                } finally { Files.deleteIfExists(tmp); }
            }
        } catch (IOException e) {
            Log.w("XDesX", "Refresh removable storage", e);
        }
    }

    static void settings(Context context) {
        try {
            context.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + context.getPackageName())).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (ActivityNotFoundException e) {
            try {
                context.startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (ActivityNotFoundException unavailable) {
                Toast.makeText(context, R.string.xd_phone_storage_unavailable, Toast.LENGTH_LONG).show();
            }
        }
    }
}
