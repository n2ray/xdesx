// SPDX-License-Identifier: GPL-3.0-only
package dev.xdesx.mcplab;

/** Package names cross both the phone permission boundary and shell commands. */
public final class PlatformPackage {
    private PlatformPackage() {}

    public static boolean valid(String name) {
        return name != null && name.length() <= 255 &&
                name.matches("[a-zA-Z][a-zA-Z0-9_]*(?:[.][a-zA-Z][a-zA-Z0-9_]*)+");
    }
}
