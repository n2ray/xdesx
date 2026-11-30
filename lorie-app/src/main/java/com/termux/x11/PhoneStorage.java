// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Environment;
import android.provider.Settings;
import android.widget.Toast;
import com.termux.x11.app.R;
import java.io.File;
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
