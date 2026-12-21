// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import com.termux.x11.ClassicTheme.Role;

public final class ThemeCheck {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    private static void palette(boolean dark, String fallback) {
        ThemePalette basic = new ThemePalette(dark, 30, name -> {
            throw new AssertionError("Unexpected system lookup " + name);
        });
        check(basic.wire.equals(fallback));
        check(new ThemePalette(dark, 34, name -> null).wire.equals(fallback));
        check(new ThemePalette(dark, 31, name -> null).wire.equals(fallback));

        String primary = dark ? "system_primary_dark" : "system_primary_light";
        String tone = dark ? "system_accent1_200" : "system_accent1_600";
        ThemePalette.SystemColor system = name -> {
            if (name.equals(primary)) return 0xff012345;
            if (name.equals(tone)) return 0xffabcdef;
            return null;
        };
        ThemePalette modern = new ThemePalette(dark, 34, system);
        ThemePalette older = new ThemePalette(dark, 33, system);
        ThemePalette partial = new ThemePalette(dark, 34,
                name -> name.equals(tone) ? Integer.valueOf(0xffabcdef) : null);
        check(modern.get(Role.FOCUS_RING) == 0xff012345);
        check(modern.wire.equals(fallback.substring(0, 36) + "012345" + fallback.substring(42)));
        check(older.get(Role.FOCUS_RING) == 0xffabcdef);
        check(partial.wire.equals(older.wire));
        check(modern.get(Role.SURFACE) == basic.get(Role.SURFACE));
        check(!modern.wire.equals(older.wire));
    }

    public static void main(String[] args) {
        for (boolean night : new boolean[]{false, true}) {
            check(ThemePalette.usesDark(0, night) == night);
            check(!ThemePalette.usesDark(1, night));
            check(ThemePalette.usesDark(2, night));
        }
        palette(false, "fffffff4f5f7fafbfd172132505e73dce1ea1257bfe0ecff1257bf");
        palette(true, "2c323d20242e191e28f4f6fcb0bbce3d4656a2c6ff273f65a2c6ff");
        check(ClassicTheme.active(true) == 0xff007eff);
        check(ClassicTheme.active(false) == ClassicTheme.accent(false));
        check(ClassicTheme.keyGrip(false) == 0xff505e73);
        check(ClassicTheme.keyDown(true) == 0x665990db);
        System.out.println("PASS appearance choices, 1.2 defaults, dynamic roles, tone and per-role fallback");
    }
}
