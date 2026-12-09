package com.termux.x11;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * The guest system's own bookkeeping, read from the app: whether its package database is coherent, which version of
 * xdesx's core it has, and which GPU driver it recorded. The install's acceptance needs these facts and the app can
 * answer them without a shell into the container — the files are the app's own.
 *
 * <p>"Coherent" is the thing that was missing: a dpkg killed mid-way (the app used to kill xdesk-update five minutes
 * after a start) left packages half-configured forever, and nothing noticed. Here a package that is not
 * {@code install ok installed}, or a journal left in {@code var/lib/dpkg/updates}, is a finding, not a detail.
 */
final class SystemHealth {
    /** Debian's own words for a package that is fully installed. */
    private static final String INSTALLED = "install ok installed";

    /**
     * The states that need nothing: installed, removed with its config files left ({@code apt remove} does that all the
     * time), and purged. Everything else is a transaction that did not finish — {@code install ok unpacked},
     * {@code half-configured}, {@code triggers-pending} — and that is exactly what {@code dpkg --audit} reports.
     */
    private static boolean settled(String status) {
        return INSTALLED.equals(status) || "deinstall ok config-files".equals(status)
                || "purge ok not-installed".equals(status) || "hold ok installed".equals(status);
    }

    final int packages, broken, journal;
    /** xdesk-core's version, "" when the package is not installed. */
    final String core;
    /** The driver recorded by xdesk-gpu ("mesa 2026-…-xdesk6"), "" when none. */
    final String gpu;
    /** True when Ubuntu's Mesa packages are pinned, in /etc/apt/preferences.d/xdesk-mesa (written by xdesk-gpu). */
    final boolean mesaPinned;

    private SystemHealth(int packages, int broken, int journal, String core, String gpu, boolean mesaPinned) {
        this.packages = packages;
        this.broken = broken;
        this.journal = journal;
        this.core = core;
        this.gpu = gpu;
        this.mesaPinned = mesaPinned;
    }

    static final SystemHealth NONE = new SystemHealth(0, 0, 0, "", "", false);

    boolean clean() { return broken == 0 && journal == 0; }

    /** Reads the installed system under {@code rootfs}; cheap enough for the status line (one pass over the database). */
    static SystemHealth of(File rootfs) {
        if (!new File(rootfs, ".xdesk-ok").isFile()) return NONE;
        int packages = 0, broken = 0;
        String core = "";
        File status = new File(rootfs, "var/lib/dpkg/status");
        try (BufferedReader r = new BufferedReader(new FileReader(status))) {
            boolean inCore = false;
            String version = "", state = "";
            for (String line; (line = r.readLine()) != null; ) {
                if (line.isEmpty()) {
                    if (inCore && INSTALLED.equals(state)) core = version;
                    inCore = false;
                    continue;
                }
                if (line.startsWith("Package: ")) {
                    String pkg = line.substring(9).trim();
                    if (!pkg.isEmpty()) packages++;
                    inCore = "xdesk-core".equals(pkg);
                    version = state = "";
                } else if (line.startsWith("Version: ")) {
                    version = line.substring(9).trim();
                } else if (line.startsWith("Status: ")) {
                    state = line.substring(8).trim();
                    // "install ok installed" is the only state a working package is in; half-installed, unpacked and
                    // half-configured are what an interrupted dpkg leaves behind
                    if (!settled(state)) broken++;
                }
            }
            if (inCore && INSTALLED.equals(state)) core = version;
        } catch (IOException missing) {
            // No package database yet: an image that was never started reports itself through the caller's own state
            return new SystemHealth(packages, broken, journal(rootfs), core, gpu(rootfs), false);
        }
        return new SystemHealth(packages, broken, journal(rootfs), core, gpu(rootfs),
                new File(rootfs, "etc/apt/preferences.d/xdesk-mesa").isFile());
    }

    /** Unfinished dpkg transactions still waiting in /var/lib/dpkg/updates (0000, 0001, …). */
    private static int journal(File rootfs) {
        File[] left = new File(rootfs, "var/lib/dpkg/updates").listFiles();
        int n = 0;
        if (left != null) for (File f : left) if (f.getName().matches("[0-9]{4,}")) n++;
        return n;
    }

    private static String gpu(File rootfs) {
        File state = new File(rootfs, "var/lib/xdesk/gpu");
        if (!state.isFile()) return "";
        try {
            java.util.List<String> lines = Files.readAllLines(state.toPath(), StandardCharsets.UTF_8);
            for (String line : lines) {
                String l = line.trim();
                if (l.startsWith("mesa ")) return l;
            }
            return lines.isEmpty() ? "" : lines.get(0).trim();
        } catch (IOException e) {
            return "";
        }
    }

    /** "xdesk6" out of "mesa 2026-12-09-b84f02a451-xdesk6", so a check can compare it with the APK's own bundle id. */
    String gpuTag() {
        int i = gpu.lastIndexOf('-');
        return i > 0 ? gpu.substring(i + 1) : gpu;
    }

    /** One line for the log: what a check asserts. */
    String line() {
        return "pkgs=" + packages + " core=" + (core.isEmpty() ? "-" : core) + " bad=" + broken
                + " journal=" + journal + " mesa=" + (mesaPinned ? "pinned" : "unpinned")
                + " gpu=" + (gpu.isEmpty() ? "-" : gpuTag());
    }

    @Override public String toString() { return line(); }
}
