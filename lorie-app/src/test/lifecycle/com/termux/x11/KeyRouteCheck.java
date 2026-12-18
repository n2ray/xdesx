package com.termux.x11;

/** Every situation of the desktop and who has the physical keyboard in it. */
public final class KeyRouteCheck {
    private static void expect(KeyRoute want, boolean ready, boolean field, boolean window, boolean full, boolean mac, boolean visible) {
        KeyRoute got = KeyRoute.of(ready, field, window, full, mac, visible);
        if (got != want) throw new AssertionError(got + " instead of " + want);
    }

    public static void main(String[] args) {
        expect(KeyRoute.DESKTOP, true, false, false, false, false, true);  // a Linux, Android or Mac window, or none
        expect(KeyRoute.ANDROID, true, false, false, false, false, false); // the desktop is not up
        expect(KeyRoute.MAC, true, false, false, true, true, true);
        expect(KeyRoute.MAC, true, false, false, true, true, false);       // its viewer covers the desktop's window
        expect(KeyRoute.ANDROID, true, false, false, true, false, true);   // an Android app in fullscreen
        expect(KeyRoute.ANDROID, true, true, false, true, true, true);     // a Mac's sign-in in fullscreen
        expect(KeyRoute.ANDROID, true, true, false, false, false, true);   // its sign-in in a window, a field on the phone
        expect(KeyRoute.ANDROID, true, false, true, false, false, true);   // a window given the real devices
        expect(KeyRoute.ANDROID, false, false, false, true, true, true);   // on the way into or out of fullscreen
        expect(KeyRoute.ANDROID, false, false, false, false, false, true);
    }
}
