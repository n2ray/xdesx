// SPDX-License-Identifier: GPL-3.0-only
package dev.xdesx.mcplab;

/** Package names cross both the phone permission boundary and shell diagnostics. */
public final class PlatformPackage {
    public static final String XHS = "com.xingin.xhs";
    public static final String DOUYIN = "com.ss.android.ugc.aweme";
    private PlatformPackage() {}

    public static boolean valid(String name) {
        return name != null && name.length() <= 255 &&
                name.matches("[a-zA-Z][a-zA-Z0-9_]*(?:[.][a-zA-Z][a-zA-Z0-9_]*)+");
    }

    public static boolean hasSearch(String name) {
        return XHS.equals(name) || DOUYIN.equals(name);
    }

    static String resolve(String name) {
        if ("red".equals(name) || "xhs".equals(name)) return XHS;
        if ("dy".equals(name) || "douyin".equals(name)) return DOUYIN;
        if (!valid(name)) throw new IllegalArgumentException();
        return name;
    }
}
