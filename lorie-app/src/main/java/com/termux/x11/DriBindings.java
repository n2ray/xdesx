package com.termux.x11;

import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.TimeUnit;

/**
 * The phone's GPU, where a Linux program looks for a GPU: /dev/dri.
 *
 * The KGSL device (/dev/kgsl-3d0) is a character device with no name, no DRM class and no PCI identity, so libdrm's own
 * enumeration - the one a browser links and calls before it can decode anything - does not see a device at all; Chrome
 * then says "drmGetDevices2() has not found any devices" and hands video to the CPU. Burrow can present that node as
 * /dev/dri/renderD128 with one identity everywhere the guest sees it; what it cannot make up is the backing files, because
 * the app's own storage is the only place both the app and the guest can read, and Android's /dev and /sys are not writable.
 * So they are prepared here, once, by assets/linux/prepare-dri.sh: an empty /dev/dri/renderD128 for the directory listing
 * (the more specific binding opens the real device), and a small sysfs tree in the shape the kernel's PCI devices have -
 * the device in the PCI bus tree, and the DRM class link as a link to it. The tree is cached under the app's files,
 * keyed by the identity in it. The node's number, /sys/dev/char/226:128, goes into the session's own char tree, which
 * the cameras name theirs in too (CharTree): the kernel keeps one directory of them for the whole system.
 *
 * The identity is the one thing here that can be wrong without being broken: Chrome compares the device libdrm reports
 * against the GPU its own scan found, so the two have to be the same numbers. 5143:0001 is Qualcomm, no Adreno entry in
 * Chrome's blocklists matches it on Linux - and if a future build reports something else, the identity is a file, not a
 * build: ~/.config/burrow/dri-pci-id, "VVVV:DDDD".
 *
 * The facade replaces /dev/dri, /sys/class/drm and /sys/bus/pci for the session it is added to: a phone has one GPU,
 * and a session is either drawing on it through XDesk's stack or not using it at all.
 */
final class DriBindings {
    /** What Chrome's GPU scan and libdrm both see; Qualcomm, and a device id that is nobody's blocklist entry. */
    private static final String DEFAULT_IDENTITY = "5143:0001";
    /** Bumped when the tree's shape changes: an older tree under the same name would not be rebuilt. */
    private static final String TREE_VERSION = "dri-v3-";
    /** The render node, in the PCI tree this facade builds: the device, and the name libdrm knows it by. */
    private static final String NODE = "/sys/bus/pci/devices/0000:00:00.0/drm/renderD128";
    /** The tree's pieces that have to be there for the bindings to mean anything. */
    private static final String[] REQUIRED = {
            "dev/dri/renderD128",
            "sys/bus/pci/devices/0000:00:00.0/uevent",
            "sys/class/drm/renderD128",
    };

    private DriBindings() {}

    /** Whether this phone has the GPU node the facade is for: a character device at /dev/kgsl-3d0. */
    static boolean phoneGpu() {
        try {
            StructStat st = Os.stat("/dev/kgsl-3d0");
            return OsConstants.S_ISCHR(st.st_mode);
        } catch (ErrnoException e) {
            return false;
        }
    }

    /** The bindings for the faceted node: its files, the render node on KGSL, and the sysfs views underneath them. */
    static synchronized void add(List<String> cmd, File storage, File home, InputStream script, CharTree chars)
            throws IOException, InterruptedException {
        String identity = configuredIdentity(home);
        File tree = new File(storage, TREE_VERSION + identity.replace(':', '-'));
        if (!prepared(tree))
            prepare(tree, script, identity);
        cmd.add("-b"); cmd.add(new File(tree, "dev/dri").getPath() + ":/dev/dri");
        // The binding that opens the phone's GPU; the file under dev/dri only makes the name appear in the listing.
        cmd.add("-b"); cmd.add("/dev/kgsl-3d0:/dev/dri/renderD128");
        // -B, not -b: the links in this tree are guest paths, which are only right once resolved inside the guest. Two
        // colon-free roots: a binding's guest path cannot hold the ':' the device's own names have
        // (/sys/bus/pci/devices/0000:00:00.0), because HOST:GUEST is split at the first one.
        for (String path : new String[] {"/sys/bus/pci", "/sys/class/drm"}) {
            cmd.add("-B"); cmd.add(new File(tree, path.substring(1)).getPath() + ":" + path);
        }
        // The name a program that holds the node finds it by: its number, in the session's /sys/dev/char.
        chars.put(226, 128, NODE);
    }

    private static String configuredIdentity(File home) throws IOException {
        File file = new File(home, ".config/burrow/dri-pci-id");
        String identity = DEFAULT_IDENTITY;
        if (file.isFile()) {
            byte[] bytes = Files.readAllBytes(file.toPath());
            identity = new String(bytes, StandardCharsets.US_ASCII).trim();
        }
        if (!identity.matches("[0-9a-fA-F]{4}:[0-9a-fA-F]{4}"))
            throw new IOException(file + " must hold VVVV:DDDD (four hex digits each), not '" + identity + "'");
        return identity.toLowerCase(Locale.ROOT);
    }

    private static boolean prepared(File tree) {
        // Not File.exists(): two of these are links to guest paths (/sys/bus/pci/...), which do not exist on Android's
        // side, so following them would call every finished tree incomplete
        for (String path : REQUIRED)
            if (!Files.exists(new File(tree, path).toPath(), java.nio.file.LinkOption.NOFOLLOW_LINKS))
                return false;
        return true;
    }

    /**
     * Runs the asset's script on Android's own shell into a private staging directory, then renames it into place, so a
     * session never sees half a tree (two sessions starting at once both end up with one complete tree).
     */
    private static void prepare(File tree, InputStream script, String identity) throws IOException, InterruptedException {
        File stage = new File(tree.getParentFile(), ".stage-" + tree.getName() + "-" + System.nanoTime());
        try {
            if (!stage.mkdirs() && !stage.isDirectory())
                throw new IOException("cannot create " + stage);
            File generator = new File(stage, "prepare-dri.sh");
            File log = new File(stage, "prepare.log");
            try (OutputStream out = Files.newOutputStream(generator.toPath())) {
                copy(script, out);
            }
            File output = new File(stage, "tree");
            Process process = new ProcessBuilder("/system/bin/sh", generator.getPath(), output.getPath(),
                    identity.substring(0, 4), identity.substring(5))
                    .redirectErrorStream(true).redirectOutput(log).start();
            try {
                if (!process.waitFor(20, TimeUnit.SECONDS))
                    throw new IOException("preparing " + tree.getName() + " timed out");
                if (process.exitValue() != 0)
                    throw new IOException("preparing " + tree.getName() + ": "
                            + new String(Files.readAllBytes(log.toPath()), StandardCharsets.UTF_8).trim());
            } finally {
                if (process.isAlive()) {
                    process.destroyForcibly();
                    process.waitFor();
                }
            }
            if (!output.renameTo(tree) && !tree.isDirectory())   // another session published its own
                throw new IOException("cannot publish " + tree);
        } finally {
            remove(stage);
        }
        if (!prepared(tree))
            throw new IOException("the tree at " + tree + " is incomplete");
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buffer = new byte[8192];
        int read;
        while ((read = in.read(buffer)) > 0)
            out.write(buffer, 0, read);
    }

    private static void remove(File file) {
        if (file.isDirectory() && !Files.isSymbolicLink(file.toPath())) {
            File[] children = file.listFiles();
            if (children != null)
                for (File child : children)
                    remove(child);
        }
        //noinspection ResultOfMethodCallIgnored
        file.delete();
    }
}
