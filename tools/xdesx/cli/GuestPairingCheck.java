// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.PosixFilePermissions;

/** Run with a fresh temporary directory. Uses dummy strings only. */
public final class GuestPairingCheck {
    private static void require(boolean value) {
        if (!value) throw new AssertionError();
    }

    private static void mustReject(Path home) throws Exception {
        try (GuestPairing unexpected = GuestPairing.publish(home.toFile(), "{}")) {
            throw new AssertionError("unexpected overwrite");
        } catch (IOException expected) {}
    }

    public static void main(String[] args) throws Exception {
        Path home = Path.of(args[0]).toRealPath();
        Path pair = home.resolve(".config/xdesx/open-v1.json");
        try (GuestPairing first = GuestPairing.publish(home.toFile(), "{\"port\":12345}")) {
            require(Files.readString(pair).contains("\"port\":12345"));
            require(Files.getPosixFilePermissions(pair).equals(PosixFilePermissions.fromString("rw-------")));
            try (GuestPairing second = GuestPairing.publish(home.toFile(), "{\"port\":54321}")) {
                first.close();
                require(Files.readString(pair).contains("\"port\":54321"));
            }
            require(!Files.exists(pair));
        }
        // Switched off, then on again: the late close of the one leaves the other alone
        GuestPairing off = GuestPairing.publish(home.toFile(), "{\"off\":true}");
        require(Files.readString(pair).contains("\"off\":true"));
        try (GuestPairing on = GuestPairing.publish(home.toFile(), "{\"port\":12345}")) {
            off.close();
            require(Files.readString(pair).contains("\"port\":12345"));
        }
        require(!Files.exists(pair));
        Files.createFile(pair); // cut off by a power loss
        try (GuestPairing again = GuestPairing.publish(home.toFile(), "{\"port\":12345}")) {
            require(Files.readString(pair).contains("\"port\":12345"));
        }
        Files.writeString(pair, "developer");
        mustReject(home);
        require(Files.readString(pair).equals("developer"));
        Files.delete(pair);
        Path other = Files.createDirectory(home.resolve("other"));
        Files.createSymbolicLink(pair, other.resolve("file"));
        mustReject(home);
        require(!Files.exists(other.resolve("file")));
        Files.delete(pair);
        Files.delete(pair.getParent());
        Files.createSymbolicLink(pair.getParent(), other);
        mustReject(home);
        require(!Files.exists(other.resolve("open-v1.json")));
        System.out.println("PASS private mode, rotation, stale close, revoke, conflicting pairing and symlinks");
    }
}
