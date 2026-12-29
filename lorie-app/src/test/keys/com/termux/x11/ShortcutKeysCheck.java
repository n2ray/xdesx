package com.termux.x11;

import android.view.KeyEvent;
import java.util.Map;
import java.util.TreeSet;

/**
 * A shortcut with Shift is the same in whatever order its modifiers go down, as on any X desktop. DesktopInput sends
 * Shift alone to the input method and Ctrl, Alt and Super straight to X, so the order decides which way Shift takes.
 */
public final class ShortcutKeysCheck {
    static final int SHIFT = 42, RIGHT_SHIFT = 54, CTRL = 29, ALT = 56, C = 46, TAB = 15;

    public static void main(String[] args) {
        // An input method hands Shift on to X, or keeps it for itself
        for (boolean keepsShift : new boolean[]{false, true}) {
            X x = new X(keepsShift);
            for (int shift : new int[]{SHIFT, RIGHT_SHIFT}) {
                expect(x, "Ctrl+Shift+C", new int[]{CTRL, shift, C});
                expect(x, "Ctrl+Shift+C", new int[]{shift, CTRL, C});
                expect(x, "Ctrl+Shift+Tab", new int[]{shift, CTRL, TAB});
                expect(x, "Alt+Shift+Tab", new int[]{shift, ALT, TAB});
            }
            expect(x, "Ctrl+C", new int[]{CTRL, C});
            expect(x, "Ctrl+Tab", new int[]{CTRL, TAB});

            // Shift with a shortcut is no tap of Shift, which switches the language in many input methods. Alone it is one.
            x.press(SHIFT); x.press(CTRL); x.press(C); x.release(C); x.release(CTRL); x.release(SHIFT);
            check(x.canceled, "Shift's release after a shortcut must not look like a tap");
            x.press(SHIFT); x.release(SHIFT);
            check(!x.canceled, "a tap of Shift must stay one");

            // The keys of a lost target go up
            x.press(SHIFT); x.press(CTRL);
            x.input.resetCapturedKeys();
            check(x.held.isEmpty(), "a reset leaves " + x.held);
        }
        oneCursor();
        System.out.println("ShortcutKeysCheck ok");
    }

    /** A browser's mouse has its own pointer: the desktop's cursor is in the picture only while that one does not stand in. */
    private static void oneCursor() {
        DesktopInput input = new X(false).input;
        boolean[] shown = {false};
        input.cursorShown = () -> shown[0] = true;
        LorieView v = DesktopInput.view();
        LorieView.onDesktop = false;
        check(!input.warpToDisplayPoint(2, 10, 10, 5, 5, true) && !v.browser, "a place off the desktop must leave its cursor");
        LorieView.onDesktop = true;
        check(input.warpToDisplayPoint(2, 10, 10, 5, 5, true) && v.browser, "the browser's pointer alone");
        v.browser = false;  // another X server or view: its cursor is back
        android.os.SystemClock.now += 1000;
        input.keepCursorHidden();
        check(v.browser, "two cursors while the mouse rests");
        input.move(1, 1);
        check(!v.browser && shown[0], "the phone's touchpad shows the desktop's cursor, and says so");
        input.keepCursorHidden();
        check(!v.browser, "nothing hides it again");

        input.fingerCursor(v);
        input.click(1); // The synthetic tap and its release must leave the arrow hidden.
        input.scroll(1, 0);
        check(v.finger && !v.browser, "direct touch owns only its own cursor flag");
        input.moveCalibrated(1, 1);
        check(!v.finger, "touchpad movement restores the arrow");
        input.fingerCursor(v);
        v.setFingerCursorHidden(false); // Mouse delivered straight to the virtual desktop.
        input.keepCursorHidden();
        check(!v.finger && !v.browser, "a mouse can take over without a controller event");
        input.fingerCursor(v);
        check(v.finger, "the next contact hides the arrow again");
        input.warpToDisplayPoint(2, 10, 10, 5, 5, true);
        input.restoreFingerCursor();
        check(!v.finger && v.browser, "finger cleanup must not reveal a second browser cursor");
        input.pointerGone();
    }

    private static void expect(X x, String wanted, int[] keys) {
        for (int upFirst = 0; upFirst < 2; upFirst++) {
            x.got = "";
            for (int k : keys) x.press(k);
            check(x.got.equals(wanted), java.util.Arrays.toString(keys) + " gives " + x.got + ", not " + wanted);
            for (int i = 0; i < keys.length; i++) x.release(keys[upFirst == 0 ? i : keys.length - 1 - i]);
            check(x.held.isEmpty(), wanted + " leaves " + x.held);
        }
    }

    static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    /** X and the input method: the keys down, and the last shortcut X saw. */
    static final class X {
        static X now;
        final boolean keepsShift;
        final TreeSet<Integer> held = new TreeSet<>();
        final DesktopInput input = new DesktopInput();
        String got = "";
        boolean canceled;

        X(boolean keepsShift) {
            this.keepsShift = keepsShift;
            now = this;
        }
        void press(int scan) { input.capturedKey("keyboard", scan, 1, true, true); }
        void release(int scan) { input.capturedKey("keyboard", scan, 0, true, true); }

        void key(int scan, boolean down) {
            if (!down) held.remove(scan);
            else if (held.add(scan) && scan == TAB) shortcut("Tab", held.contains(SHIFT) || held.contains(RIGHT_SHIFT));
        }
        /** As InputXKB.c: the symbol decides, Shift is pressed or released around it. */
        void symbol(int sym, boolean down) {
            if (down) shortcut(String.valueOf((char) Character.toUpperCase(sym)), Character.isUpperCase(sym));
        }
        void shortcut(String key, boolean shift) {
            got = (held.contains(CTRL) ? "Ctrl+" : "") + (held.contains(ALT) ? "Alt+" : "") + (shift ? "Shift+" : "") + key;
        }
        void ime(KeyEvent e) {
            if (e.getScanCode() != SHIFT && e.getScanCode() != RIGHT_SHIFT) throw new AssertionError("to the IME: " + e.getScanCode());
            boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
            if (!down) canceled = (e.getFlags() & KeyEvent.FLAG_CANCELED) != 0;
            if (!keepsShift) key(e.getScanCode(), down);
        }
    }
}

final class InputInjector {
    static final Map<Integer, Integer> KEYS = Map.of(42, KeyEvent.KEYCODE_SHIFT_LEFT, 54, KeyEvent.KEYCODE_SHIFT_RIGHT,
            29, KeyEvent.KEYCODE_CTRL_LEFT, 46, KeyEvent.KEYCODE_C, 15, KeyEvent.KEYCODE_TAB);
    static int metaOf(int scan) {
        return scan == 42 || scan == 54 ? KeyEvent.META_SHIFT_ON : scan == 29 ? KeyEvent.META_CTRL_ON
                : scan == 56 ? KeyEvent.META_ALT_ON | KeyEvent.META_ALT_LEFT_ON : 0;
    }
}
final class UhidKeyboard { static boolean owned(String name) { return false; } }
// These JVM tests run with the optional Android refresh hint disabled.
final class SurfaceProbe {
    static boolean keyRate;
    static void typing(LorieView viewer) {
        throw new AssertionError("Unexpected refresh hint with typing boost disabled");
    }
}
final class MainActivity {
    private static final MainActivity ONLY = new MainActivity();
    private final LorieView view = new LorieView();
    static MainActivity getInstance(String name) { return ONLY; }
    LorieView getLorieView() { return view; }
    MainActivity getWindow() { return this; }
    void injectInputEvent(KeyEvent e) { ShortcutKeysCheck.X.now.ime(e); }
}
final class LorieView {
    boolean connected() { return true; }
    boolean hasWindowFocus() { return true; }
    void sendKeyEvent(int scan, int code, boolean down) { ShortcutKeysCheck.X.now.key(scan, down); }
    void sendKeyboardKey(int scan, boolean down) { ShortcutKeysCheck.X.now.key(scan, down); }
    void sendLayoutKey(int sym, boolean down) { ShortcutKeysCheck.X.now.symbol(sym, down); }
    // Not for keys
    boolean browser, finger;
    void setFingerCursorHidden(boolean hidden) { finger = hidden; }
    static boolean onDesktop;
    void setBrowserCursor(boolean shown) { browser = shown; }
    void sendMouseEvent(float x, float y, int button, boolean down, boolean relative) {}
    float wheelX, wheelY;
    void sendMouseWheelEvent(float x, float y) { wheelX = x; wheelY = y; }
    void sendTextEvent(byte[] text) {}
    android.graphics.Point screenSize() { return null; }
    android.graphics.PointF getRealCursorPosition() { return null; }
    android.view.Display getDisplay() { return new android.view.Display(); }
    static boolean usesPhoneOutput(android.view.Display d) { return true; }
    boolean matchesPhoneSurface(int w, int h) { return true; }
    boolean mapViewPointToDesktop(float[] p) { return onDesktop; }
    void getLocationOnScreen(int[] at) {}
}
