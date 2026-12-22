package com.termux.x11;

import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * The guest's /sys/dev/char: the character devices a session presents, named as the kernel names them, by the major
 * and minor number a program's stat() gives. It is how a program that holds a descriptor finds out what it is -
 * v4l2-ctl reads /sys/dev/char/81:0/uevent before it will talk to a camera at all (libmedia_dev's
 * mi_media_detect_type), libdrm finds the render node's name that way - and the kernel's entry there is a link to the
 * device's directory, whose uevent says what it is called.
 *
 * One directory for every device the app presents, the GPU's node and the cameras' (DriBindings and VideoTree write
 * their own), bound over /sys/dev/char by the session: a Burrow binding's guest path cannot hold the ':' the names
 * have, so the directory is the unit. It lives in the session's /tmp, which is where the rest of a session's own
 * furniture is, so what a camera plugging in adds is there at once.
 */
final class CharTree {
    private final File dir;

    /** tmp: the session's directory (the one the guest sees as /tmp). */
    CharTree(File tmp) {
        dir = new File(tmp, "sys/dev/char");
    }

    /** The directory to bind over /sys/dev/char. */
    File directory() {
        dir.mkdirs();
        return dir;
    }

    /** Names device @major:@minor as @guest, the guest path a program finds the device by. */
    void put(int major, int minor, String guest) {
        File link = new File(directory(), major + ":" + minor);
        try {
            Files.deleteIfExists(link.toPath());
            Files.createSymbolicLink(link.toPath(), Paths.get(guest));
        } catch (IOException | RuntimeException e) {
            Log.w("xdesx", "sysfs: " + link, e);
        }
    }

    /** Forgets @major's devices: the ones it named are gone (the cameras changed). */
    void clear(int major) {
        String prefix = major + ":";
        File[] names = dir.listFiles();
        if (names == null) return;
        for (File name : names) if (name.getName().startsWith(prefix)) name.delete();
    }
}
