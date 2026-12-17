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

    private static final String COMPAT = "config/xdesx-wm-compat";
    private DesktopWindowMode() {}

    // Use a local identifier only. Never log the connected display's raw identity.
    static String profile(String device,int sdk,String screen,int width,int height,float hz) {
        if (screen==null || !screen.matches("w:local:[0-9]+") || width<=0 || height<=0 ||
                device==null || device.isEmpty() || !(hz>0 && hz<=1000)) return null;
        String key=device+"/"+sdk+"/"+screen+"/"+width+"x"+height+"@"+Math.round(hz*100);
        try {
            byte[] digest=java.security.MessageDigest.getInstance("SHA-256")
                    .digest(key.getBytes(StandardCharsets.UTF_8));
            return String.format(java.util.Locale.ROOT,"%064x",new java.math.BigInteger(1,digest));
        } catch (java.security.NoSuchAlgorithmException unavailable) { return null; }
    }

    // The local validation list starts empty. A profile is enrolled explicitly
    // after device acceptance. No model-wide opt-in based on resolution alone.
    static boolean automatic(File prefix,String profile) {
        if (profile==null || !profile.matches("[a-f0-9]{64}")) return false;
        for (String marker:new String[]{ONCE,ALWAYS,COMPAT})
            if (!Files.notExists(prefix.toPath().resolve(marker),LinkOption.NOFOLLOW_LINKS)) return false;
        try {
            return layers(prefix.toPath().resolve("config/verified-"+profile));
        } catch (IOException unavailable) { return false; }
    }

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
            // Recovery must also disarm an unconsumed GPU trial.
            Path trial=prefix.toPath().resolve(DesktopExperiment.REQUEST);
            if (Files.isRegularFile(trial,LinkOption.NOFOLLOW_LINKS)) Files.delete(trial);
            for (String name : new String[]{ALWAYS,ONCE}) {
                Path marker=prefix.toPath().resolve(name);
                if (layers(marker)) Files.deleteIfExists(marker);
            }
            Path block=prefix.toPath().resolve(COMPAT);
            if (Files.notExists(block,LinkOption.NOFOLLOW_LINKS)) Files.createFile(block);
            return Files.isRegularFile(block,LinkOption.NOFOLLOW_LINKS) && Files.size(block)==0
                    && !Files.exists(prefix.toPath().resolve(ONCE),LinkOption.NOFOLLOW_LINKS)
                    && !Files.exists(prefix.toPath().resolve(ALWAYS),LinkOption.NOFOLLOW_LINKS);
        } catch (IOException unavailable) { return false; }
    }
}
