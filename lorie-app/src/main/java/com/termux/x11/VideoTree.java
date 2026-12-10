package com.termux.x11;

import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;

/**
 * The phone's cameras as the guest's /sys/class/video4linux, which is where a program that enumerates by sysfs or by
 * udev (v4l2-ctl --list-devices, GStreamer's device provider, PipeWire's v4l2 monitor) looks: one entry per camera,
 * with the four files the kernel's sysfs has. The nodes themselves are Burrow's (/dev/video0 and up, src/video.c);
 * this is the name and the number a program finds before it opens one. The session binds this directory there
 * (BuiltinLinux), so a camera plugged in while the desktop runs appears at once.
 *
 * The kernel's own files: name (what QUERYCAP calls the card), index, dev ("81:0"), uevent, and the subsystem link
 * that says which class the device belongs to.
 */
final class VideoTree {
    static final String DIRECTORY = "video4linux";
    private final File dir;

    VideoTree(File tmp) {
        dir = new File(tmp, DIRECTORY);
    }

    /** @names the cameras, node i = /dev/video i, in the order the phone lists them. */
    void write(List<String> names) {
        if (!dir.isDirectory() && !dir.mkdirs()) return;
        File[] stale = dir.listFiles();
        if (stale != null) for (File f : stale) remove(f);
        for (int i = 0; i < names.size(); i++) {
            File node = new File(dir, "video" + i);
            if (!node.mkdirs()) continue;
            write(new File(node, "name"), names.get(i) + "\n");
            write(new File(node, "index"), i + "\n");
            write(new File(node, "dev"), "81:" + i + "\n");
            write(new File(node, "uevent"), "MAJOR=81\nMINOR=" + i + "\nDEVNAME=video" + i + "\n");
            try {
                Files.createSymbolicLink(new File(node, "subsystem").toPath(), Path.of("/sys/class/video4linux"));
            } catch (IOException | RuntimeException e) {
                Log.w("XDesk", "sysfs: subsystem link", e);
            }
        }
    }

    private static void write(File file, String text) {
        try {
            Files.write(file.toPath(), text.getBytes(StandardCharsets.US_ASCII));
        } catch (IOException e) {
            Log.w("XDesk", "sysfs: " + file, e);
        }
    }

    private static void remove(File file) {
        File[] children = file.listFiles();
        if (children != null) for (File child : children) remove(child);
        //noinspection ResultOfMethodCallIgnored
        file.delete();
    }
}
