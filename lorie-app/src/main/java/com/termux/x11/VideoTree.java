package com.termux.x11;

import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.List;

/**
 * The phone's cameras as the guest's /sys/class/video4linux, which is where a program that enumerates by sysfs or by
 * udev (v4l2-ctl --list-devices, GStreamer's device provider, PipeWire's v4l2 monitor) looks: one entry per camera,
 * with the four files the kernel's sysfs has. The nodes themselves are Burrow's (/dev/video0 and up, src/video.c);
 * this is the name and the number a program finds before it opens one. The session binds this directory there
 * (BuiltinLinux), so a camera plugged in while the desktop runs appears at once.
 *
 * The kernel's own files: name (what QUERYCAP calls the card), index, dev ("81:0"), uevent, and the subsystem link
 * that says which class the device belongs to. And /sys/dev/char/81:<node>, the link the kernel keeps from a device's
 * number to this entry, which is what a program that holds a descriptor - v4l2-ctl before it says anything about a
 * camera, libv4l, udev's lookups - reads the number as (CharTree).
 */
final class VideoTree {
    static final String DIRECTORY = "video4linux";
    /** V4L2's major: what a camera's node is in stat(), under the kernel's own 81. */
    private static final int MAJOR = 81;
    private final File dir;
    private final CharTree chars;

    VideoTree(File tmp) {
        dir = new File(tmp, DIRECTORY);
        chars = new CharTree(tmp);
    }

    /** @names the cameras, node i = /dev/video i, in the order the phone lists them. */
    void write(List<String> names) {
        if (!dir.isDirectory() && !dir.mkdirs()) return;
        File[] stale = dir.listFiles();
        if (stale != null) for (File f : stale) remove(f);
        chars.clear(MAJOR);
        for (int i = 0; i < names.size(); i++) {
            File node = new File(dir, "video" + i);
            if (!node.mkdirs()) continue;
            write(new File(node, "name"), names.get(i) + "\n");
            write(new File(node, "index"), i + "\n");
            write(new File(node, "dev"), MAJOR + ":" + i + "\n");
            write(new File(node, "uevent"), "MAJOR=" + MAJOR + "\nMINOR=" + i + "\nDEVNAME=video" + i + "\n");
            try {
                Files.createSymbolicLink(new File(node, "subsystem").toPath(), Paths.get("/sys/class/video4linux"));
            } catch (IOException | RuntimeException e) {
                Log.w("xdesx", "sysfs: subsystem link", e);
            }
            chars.put(MAJOR, i, "/sys/class/video4linux/video" + i);
        }
    }

    private static void write(File file, String text) {
        try {
            Files.write(file.toPath(), text.getBytes(StandardCharsets.US_ASCII));
        } catch (IOException e) {
            Log.w("xdesx", "sysfs: " + file, e);
        }
    }

    private static void remove(File file) {
        File[] children = file.listFiles();
        if (children != null) for (File child : children) remove(child);
        //noinspection ResultOfMethodCallIgnored
        file.delete();
    }
}
