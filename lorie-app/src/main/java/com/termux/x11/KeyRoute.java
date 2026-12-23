package com.termux.x11;

/**
 * Who has the physical keyboard. One owner at a time, decided here and nowhere else (XdesxActivity.syncDesktopKeys):
 * DESKTOP and MAC read it exclusively in the shell, so neither Android's window focus nor the phone's input method has a
 * say in where a key goes. X hands on what is not a shortcut of the desktop, to Android and Mac windows alike.
 */
enum KeyRoute {
    /** Android's own delivery: no desktop up, a password or a text field on the phone, an app in fullscreen or given the real devices. */
    ANDROID,
    /** X, which has the shortcuts. */
    DESKTOP,
    /** Straight to the shared Mac in fullscreen, with passthrough or without. */
    MAC;

    // Independent of the physical key route: switching from Linux to an Android
    // window keeps DESKTOP, but only the latter has its own Android input connection.
    boolean yieldPhoneIme(boolean resumed, boolean nativePointer, boolean appEditor) {
        return this == DESKTOP && resumed && nativePointer && appEditor;
    }

    static KeyRoute of(boolean ready, boolean nativeField, boolean windowPassthrough,
                       boolean fullscreen, boolean mac, boolean desktopVisible) {
        if (!ready || nativeField || windowPassthrough) return ANDROID;
        if (fullscreen) return mac ? MAC : ANDROID;
        return desktopVisible ? DESKTOP : ANDROID;
    }
}
