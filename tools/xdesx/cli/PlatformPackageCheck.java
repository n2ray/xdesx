// SPDX-License-Identifier: GPL-3.0-only
package dev.xdesx.mcplab;

public final class PlatformPackageCheck {
    public static void main(String[] args) {
        for (String invalid : new String[]{null, "", "red", ".example", "a..b", "org.draw/Activity",
                "com.a;id", "org.0a", "org.abc\n", "org." + "a".repeat(252)})
            if (PlatformPackage.valid(invalid)) throw new AssertionError(invalid);
        if (!PlatformPackage.valid("org.example.Paint_2")) throw new AssertionError();
    }
}
