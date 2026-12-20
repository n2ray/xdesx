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
        palette(false, "fffdf8f6f4efedeae3282b30646970d8d5cd235692dce9fa23456d");
        palette(true, "1213181a1b201e1f25e2e2e9c5c6d044464fb0c6ff2f4578d9e2ff");
        check(ClassicTheme.keyGrip(false) == 0xff444444);
        check(ClassicTheme.keyDown(true) == 0x665990db);
        System.out.println("PASS appearance choices, classic colors, dynamic roles, tone and per-role fallback");
    }
}
