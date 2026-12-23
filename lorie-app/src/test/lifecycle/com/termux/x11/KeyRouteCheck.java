package com.termux.x11;

/** Every situation of the desktop and who has the physical keyboard in it. */
public final class KeyRouteCheck {
    private static void expect(KeyRoute want, boolean ready, boolean field, boolean window, boolean full, boolean mac, boolean visible) {
        KeyRoute got = KeyRoute.of(ready, field, window, full, mac, visible);
        if (got != want) throw new AssertionError(got + " instead of " + want);
    }

    public static void main(String[] args) {
        if (!KeyRoute.manualImeTarget(55,55,55,7,7,0) || !KeyRoute.manualImeTarget(55,60,60,7,7,5))
            throw new AssertionError("manual IME window or fullscreen");
        if (KeyRoute.manualImeTarget(55,55,56,7,7,1) || KeyRoute.manualImeTarget(55,55,55,7,8,1)
                || KeyRoute.manualImeTarget(55,55,55,-1,-1,1) || KeyRoute.manualImeTarget(55,55,55,7,7,-1)
                || KeyRoute.manualImeTarget(55,55,55,7,7,501) || KeyRoute.manualImeTarget(55,0,0,7,7,1))
            throw new AssertionError("stale manual IME focus");
        if (KeyRoute.sharedEditorFocus(36, false) || !KeyRoute.sharedEditorFocus(37, false)
                || KeyRoute.sharedEditorFocus(37, true)) throw new AssertionError("display focus policy");
        if (KeyRoute.outgoingEditor(43, -1, 44) != 43 || KeyRoute.outgoingEditor(44, 43, 45) != 44
                || KeyRoute.outgoingEditor(-1, 43, 44) != 43) throw new AssertionError("wrong outgoing display");
        if (KeyRoute.outgoingEditor(43, -1, 43) != -1 || KeyRoute.outgoingEditor(-1, 43, 43) != -1
                || KeyRoute.outgoingEditor(-1, -1, 44) != -1 || KeyRoute.outgoingEditor(0, -1, 44) != -1)
            throw new AssertionError("same editor, pop-up return or first focus");
        KeyRoute.EditorPress press = new KeyRoute.EditorPress();
        if (press.schedule(100)) throw new AssertionError("no user press");
        press.press(55, 100);
        if (!press.schedule(150) || press.schedule(175) || press.take(55, 425) >= 0
                || press.take(55, 430) != 100 || press.take(55, 500) >= 0 || press.schedule(505))
            throw new AssertionError("only one settled check per press");
        press.press(55, 600);
        press.schedule(650);
        press.press(56, 750);
        if (!press.schedule(800) || press.take(56, 930) >= 0 || press.take(55, 1080) >= 0
                || press.take(56, 1090) >= 0) throw new AssertionError("stale callback or different owner");
        press.press(55, 1200);
        if (press.schedule(1851)) throw new AssertionError("late task event");
        press.press(55, 2000);
        press.schedule(2400);
        if (press.take(55, 3101) >= 0) throw new AssertionError("stalled handler");
        press.press(55, 3200);
        press.schedule(3300);
        press.press(-1, 3350);
        if (press.take(55, 3600) >= 0 || press.schedule(3610)) throw new AssertionError("cancelled");
        if (!KeyRoute.recoverIme(500, 400, 900, false, false)
                || KeyRoute.recoverIme(500, 500, 900, false, false)
                || KeyRoute.recoverIme(500, 600, 900, false, false)
                || KeyRoute.recoverIme(500, 400, 900, true, false)
                || KeyRoute.recoverIme(500, 400, 900, false, true)
                || KeyRoute.recoverIme(500, 400, 1601, false, false))
            throw new AssertionError("respect toolbar, dismissal, hardware and visible IME");
        if (!KeyRoute.DESKTOP.bindDesktopEditor(false, false, false)
                || KeyRoute.DESKTOP.bindDesktopEditor(true, false, false)
                || KeyRoute.DESKTOP.bindDesktopEditor(false, true, false)
                || KeyRoute.DESKTOP.bindDesktopEditor(false, false, true)
                || KeyRoute.ANDROID.bindDesktopEditor(false, false, false)
                || KeyRoute.MAC.bindDesktopEditor(false, false, false))
            throw new AssertionError("defer physical layout binding until back on desktop");
        KeyRoute.VisibleIme ime = new KeyRoute.VisibleIme();
        if (ime.dismiss(38,100) || ime.dismiss(-1,100)) throw new AssertionError("no keyboard");
        ime.shown(38);
        ime.keepOwner(38);
        if (ime.dismiss(39,100) || !ime.dismiss(38,100) || ime.dismiss(38,100)) throw new AssertionError("duplicate or misrouted hide");
        if (ime.dismiss(38,300) || !ime.dismiss(38,1000)) throw new AssertionError("manual retry");
        if (!ime.hidden() || ime.hidden() || ime.dismiss(38,1100)) throw new AssertionError("restore once");
        ime.shown(38);
        ime.keepOwner(-1);
        ime.keepOwner(38);
        if (ime.dismiss(38,100) || ime.hidden()) throw new AssertionError("stale editor after resume");
        ime.shown(39);
        if (!ime.hidden() || ime.hidden()) throw new AssertionError("IME hid itself");
        ime.shownManually(38);
        ime.keepOwner(38);
        if (!ime.manual() || ime.dismiss(39,100) || !ime.dismiss(38,100) || ime.dismiss(38,101))
            throw new AssertionError("manual hide must stay with current controller");
        if (!ime.hidden() || ime.manual()) throw new AssertionError("manual hide leaked into next session");
        ime.shownManually(38);
        ime.keepOwner(39);
        if (ime.manual() || ime.dismiss(38,200)) throw new AssertionError("stale manual owner");
        ime.shownManually(39);
        ime.shown(39);
        if (ime.manual() || !ime.dismiss(39,300)) throw new AssertionError("app show must reclaim dismissal");
        KeyRoute desktop = KeyRoute.of(true, false, false, false, false, true);
        if (!desktop.yieldPhoneIme(true, true, true)) throw new AssertionError("Android window");
        if (desktop.yieldPhoneIme(true, true, false)) throw new AssertionError("desktop, grab or Mac");
        if (desktop.yieldPhoneIme(false, true, true)) throw new AssertionError("paused controller");
        if (desktop.yieldPhoneIme(true, false, true)) throw new AssertionError("pointer capture fallback");
        if (KeyRoute.ANDROID.yieldPhoneIme(true, true, true) ||
                KeyRoute.MAC.yieldPhoneIme(true, true, true)) throw new AssertionError("non-desktop route");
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
