package com.termux.x11;

import java.nio.file.Files;
import java.nio.file.Path;

public final class DesktopWindowModeCheck {
    private static void expect(boolean ok) {
        if (!ok) throw new AssertionError("Unexpected desktop preference");
    }

    public static void main(String[] args) throws Exception {
        Path dir=Files.createTempDirectory("xdesx-wm-mode");
        Path run=Files.createDirectory(dir.resolve("run"));
        Path config=Files.createDirectory(dir.resolve("config"));
        Path once=run.resolve("xdesx-wm-once"), always=config.resolve("xdesx-wm");
        try {
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            Files.writeString(once,"layers");
            expect(DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(DesktopWindowMode.clearLayers(dir.toFile()));
            Files.writeString(always,"layers\n");
            expect(DesktopWindowMode.wantsLayers(dir.toFile()));
            Files.writeString(once,"");
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(!DesktopWindowMode.clearLayers(dir.toFile()));
            expect(Files.size(once)==0 && !Files.exists(always));
            Files.delete(once);
            Files.writeString(always,"unknown");
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            expect(!DesktopWindowMode.clearLayers(dir.toFile()));
            expect(Files.readString(always).equals("unknown"));
            Files.writeString(always,"layers\n");
            Files.createSymbolicLink(once,always);
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
            Files.delete(once);
            expect(DesktopWindowMode.clearLayers(dir.toFile()));
            expect(!DesktopWindowMode.wantsLayers(dir.toFile()));
        } finally {
            Files.deleteIfExists(once);
            Files.deleteIfExists(always);
            Files.delete(run);
            Files.delete(config);
            Files.delete(dir);
        }
    }
}
