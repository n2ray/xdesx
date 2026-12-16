package com.termux.x11;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.charset.StandardCharsets;

/** Private settings shared with the desktop shell and its panel. A marker
 * that belongs to a developer or a newer version is never removed here. */
final class DesktopWindowMode {
    private static final String ONCE = "run/xdesx-wm-once";
    private static final String ALWAYS = "config/xdesx-wm";

    private DesktopWindowMode() {}

    private static boolean layers(Path marker) throws IOException {
        if (!Files.isRegularFile(marker,LinkOption.NOFOLLOW_LINKS) || Files.size(marker)>7) return false;
        String value=new String(Files.readAllBytes(marker),StandardCharsets.US_ASCII);
        return value.equals("layers\n") || value.equals("layers");
    }

    static boolean wantsLayers(File prefix) {
        try {
            Path once=prefix.toPath().resolve(ONCE);
            return layers(Files.exists(once,LinkOption.NOFOLLOW_LINKS) ? once : prefix.toPath().resolve(ALWAYS));
        } catch (IOException ignored) { return false; }
    }

    static boolean clearLayers(File prefix) {
        try {
            for (String name : new String[]{ALWAYS,ONCE}) {
                Path marker=prefix.toPath().resolve(name);
                if (layers(marker)) Files.deleteIfExists(marker);
            }
            return !Files.exists(prefix.toPath().resolve(ONCE),LinkOption.NOFOLLOW_LINKS)
                    && !Files.exists(prefix.toPath().resolve(ALWAYS),LinkOption.NOFOLLOW_LINKS);
        } catch (IOException unavailable) { return false; }
    }
}
