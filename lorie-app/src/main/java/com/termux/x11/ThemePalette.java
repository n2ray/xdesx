// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import com.termux.x11.ClassicTheme.Role;

/** One resolved palette for the Android controls and the existing GTK panel-state field. */
final class ThemePalette {
    interface SystemColor {
        // Null means the resource does not exist on this system.
        Integer find(String name);
    }

    static boolean usesDark(int choice, boolean systemDark) {
        return choice == 2 || (choice == 0 && systemDark);
    }

    private final int[] colors;
    final String wire;

    ThemePalette(boolean night, int sdk, SystemColor system) {
        Role[] roles = Role.values();
        colors = new int[roles.length];
        StringBuilder rgb = new StringBuilder(roles.length * 6);
        for (Role role : roles) {
            Integer value = null;
            if (sdk >= 34)
                value = system.find("system_" + role.resource + (night ? "_dark" : "_light"));
            if (value == null && sdk >= 31)
                value = system.find("system_" + (night ? role.darkTone : role.lightTone));
            int color = value == null ? (night ? role.dark : role.light) : value;
            colors[role.ordinal()] = color;
            rgb.append(Integer.toHexString(color | 0xff000000), 2, 8);
        }
        wire = rgb.toString();
    }

    int get(Role role) { return colors[role.ordinal()]; }
}
