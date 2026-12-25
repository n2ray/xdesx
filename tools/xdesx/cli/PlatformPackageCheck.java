// SPDX-License-Identifier: GPL-3.0-only
package dev.xdesx.mcplab;

public final class PlatformPackageCheck {
    public static void main(String[] args) {
        for (String invalid : new String[]{null, "", "red", ".example", "a..b", "org.draw/Activity",
                "com.a;id", "org.0a", "org.abc\n", "org." + "a".repeat(252)}) {
            if (PlatformPackage.valid(invalid)) throw new AssertionError(invalid);
        }
        String pkg = "org.example.Paint_2";
        if (!PlatformPackage.resolve(pkg).equals(pkg) || PlatformPackage.hasSearch(pkg))
            throw new AssertionError();
        for (String alias : new String[]{"red", "xhs", "dy", "douyin"}) {
            if (!PlatformPackage.hasSearch(PlatformPackage.resolve(alias))) throw new AssertionError(alias);
        }
        try {
            PlatformPackage.resolve("org.draw;echo");
            throw new AssertionError();
        } catch (IllegalArgumentException expected) {}
    }
}
