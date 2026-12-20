package com.termux.x11;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Reads the address GitHub's "latest release" link leads to. No Android in here: ReleaseTagCheck runs it on a JVM. */
final class ReleaseTag {
    private static final Pattern RELEASE = Pattern.compile("https://github\\.com/n2ray/xdesx/releases/tag/v(\\d{1,2})\\.(\\d{1,2})\\.(\\d{1,2})");

    /** "1.1.2", or null when the address is no public xdesx release. */
    static String version(String address) {
        Matcher m = match(address);
        return m == null ? null : m.group(1) + "." + m.group(2) + "." + m.group(3);
    }

    /** The versionCode of that release's APK, as lorie-app/build.gradle makes it: above its betas. 0 when it is none. */
    static int versionCode(String address) {
        Matcher m = match(address);
        return m == null ? 0 : 1000000 + (Integer.parseInt(m.group(1)) * 10000 + Integer.parseInt(m.group(2)) * 100
            + Integer.parseInt(m.group(3))) * 1000 + 999;
    }

    private static Matcher match(String address) {
        Matcher m = RELEASE.matcher(address == null ? "" : address);
        return m.matches() ? m : null;
    }

    private ReleaseTag() { }
}
