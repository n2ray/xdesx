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

    // Android 17 can restore the next editor while the previous display is still
    // requesting a hide. Ordinary app windows share focus. The Mac viewer must
    // retain its own focus and must not take the desktop's physical keyboard.
    static boolean sharedEditorFocus(int sdk, boolean mac) {
        return sdk >= 37 && !mac;
    }

    static int outgoingEditor(int current, int blurred, int next) {
        int old = current > 0 ? current : blurred;
        return old > 0 && old != next ? old : -1;
    }

    // A queued manual keyboard transfer must not follow the user to another task.
    static boolean manualImeTarget(int window, int display, int current, int hostTask,
                                   int visibleTask, long ageMs) {
        return window > 0 && display > 0 && display == current && hostTask > 0 &&
                hostTask == visibleTask && ageMs >= 0 && ageMs <= 500;
    }

    // A layout refresh must not replace an Android app's live input connection.
    boolean bindDesktopEditor(boolean appEditor, boolean fullscreen, boolean phoneIme) {
        return this == DESKTOP && !appEditor && !fullscreen && !phoneIme;
    }

    /** Never carry a keyboard dismissal across editor changes or repeat during its animation. */
    static final class VisibleIme {
        private int owner=-1;
        private long requestedAt=-1;

        private boolean manual;

        void shown(int display) { owner=display; requestedAt=-1; manual=false; }
        void shownManually(int display) { shown(display); manual=true; }
        boolean manual() { return manual && owner>0; }
        void keepOwner(int display) {
            if (owner!=display) { owner=-1; manual=false; }
        }
        boolean dismiss(int display,long now) {
            if (display<=0 || display!=owner || (requestedAt>=0 && now-requestedAt<750)) return false;
            requestedAt=now;
            return true;
        }
        boolean hidden() {
            boolean restore=requestedAt>=0 || owner>0;
            shown(-1);
            return restore;
        }
    }

    static KeyRoute of(boolean ready, boolean nativeField, boolean windowPassthrough,
                       boolean fullscreen, boolean mac, boolean desktopVisible) {
        if (!ready || nativeField || windowPassthrough) return ANDROID;
        if (fullscreen) return mac ? MAC : ANDROID;
        return desktopVisible ? DESKTOP : ANDROID;
    }
}
