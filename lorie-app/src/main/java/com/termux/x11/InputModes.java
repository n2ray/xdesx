package com.termux.x11;

import android.content.Context;
import android.content.SharedPreferences;

/**
 * The one input choice, 像平板 / 像电脑 (INPUT.md §4), remembered per Android app by its package (the keys
 * AppSession always used, so what was saved stays).
 * What a choice means for each kind of surface is the Router's (Router.likeTablet): only targets that take touches
 * act on it, so a Mac or an X window is 像电脑 whatever is stored.
 */
final class InputModes {
    private static InputModes instance;
    private final SharedPreferences prefs;

    private InputModes(Context c) {
        prefs = c.getSharedPreferences("app_touch_mode", Context.MODE_PRIVATE);
    }

    static synchronized InputModes get(Context c) {
        if (instance == null) instance = new InputModes(c.getApplicationContext());
        return instance;
    }

    /** An Android app's choice; default 像电脑. */
    boolean tabletPackage(String pkg) {
        return pkg != null && prefs.getBoolean(pkg, false);
    }

    void setPackage(String pkg, boolean tablet) {
        prefs.edit().putBoolean(pkg, tablet).apply();
    }
}
