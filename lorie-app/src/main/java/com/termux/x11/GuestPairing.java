// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.Arrays;

/** The CLI and the Android app share the same private guest home. Never use /mnt/xdesx. */
final class GuestPairing implements AutoCloseable {
    private static final String PREFIX = "{\"owner\":\"xdesx-android-v1\",";
    private final Path file;
    private final byte[] data;

    private GuestPairing(Path file, byte[] data) {
        this.file = file;
        this.data = data;
    }

    static GuestPairing publish(File home, String config) throws IOException {
        if (!config.startsWith("{") || !config.endsWith("}") || config.length() > 256)
            throw new IOException("invalid pairing");
        Path root = home.toPath().toAbsolutePath();
        if (!root.equals(root.toRealPath())) throw new IOException("invalid guest home");
        Path dir = root.resolve(".config/xdesx");
        if (!dir.toFile().getCanonicalFile().equals(dir.toFile())) throw new IOException("linked guest config");
        Files.createDirectories(dir);
        if (!dir.equals(dir.toRealPath())) throw new IOException("invalid guest config");
        Path file = dir.resolve("open-v1.json");
        if (Files.exists(file, LinkOption.NOFOLLOW_LINKS)) {
            // An unclean Android exit can leave our own expired key, a power cut an empty file.
            // Never replace a developer pairing.
            if (!Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS) || Files.size(file) > 320 || (Files.size(file) > 0 &&
                    !new String(Files.readAllBytes(file), StandardCharsets.UTF_8).startsWith(PREFIX)))
                throw new IOException("pairing already exists");
        }
        byte[] value = (PREFIX + config.substring(1)).getBytes(StandardCharsets.UTF_8);
        Path temp = Files.createTempFile(dir, ".open-", ".tmp",
                PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rw-------")));
        try {
            Files.write(temp, value, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS);
            Files.move(temp, file, StandardCopyOption.ATOMIC_MOVE);
            return new GuestPairing(file, value);
        } finally {
            Files.deleteIfExists(temp);
        }
    }

    @Override public void close() throws IOException {
        if (Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS) && Files.size(file) == data.length
                && Arrays.equals(Files.readAllBytes(file), data)) Files.deleteIfExists(file);
    }
}
