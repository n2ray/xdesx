package com.termux.x11;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** What the keyboards-only reader tells the desktop about Alt and Tab while an Android window has the keyboard. */
public final class SwitchKeysCheck {
    private static final int TAB = 15, ALT = 56, SHIFT = 42, A = 30;
    private static final List<String> heard = new ArrayList<>();

    private static void expect(String... what) {
        if (!heard.equals(Arrays.asList(what))) throw new AssertionError(heard + " instead of " + Arrays.toString(what));
        heard.clear();
    }

    public static void main(String[] args) throws Exception {
        EvdevReader reader = EvdevReader.switchKeys(new EvdevReader.Sink() {
            public void onForwarding(boolean on, int count) { }
            public void onDeviceCount(int count, boolean removed) { }
            public void onModifiersUp() { }
            public void onMove(int dx, int dy) { }
            public void onWheel(int v, int h) { }
            public void onButton(int code, boolean down) { throw new AssertionError("button"); }
            public void onKey(int code, int value) { throw new AssertionError("key"); }
            public void onKeyboardUsed() { }
            public void onGameKey() { throw new AssertionError("game key"); }
            public void onSwitchKey(int step) { heard.add("switch " + step); }
            public void onAlt(boolean down) { heard.add("alt " + down); }
        });
        var key = EvdevReader.class.getDeclaredMethod("handleKey", int.class, int.class, int.class);
        key.setAccessible(true);
        key.invoke(reader, 3, A, 1);
        key.invoke(reader, 3, A, 0);
        expect(); // ordinary keys stay with the reader
        key.invoke(reader, 3, ALT, 1);
        key.invoke(reader, 3, ALT, 2); // autorepeat
        expect("alt true");
        key.invoke(reader, 3, TAB, 1);
        key.invoke(reader, 3, SHIFT, 1);
        key.invoke(reader, 3, TAB, 1);
        expect("switch 1", "switch -1");
        key.invoke(reader, 3, ALT, 0);
        expect("alt false", "switch 0");
        // Events lost with Alt down: nobody will report it up
        key.invoke(reader, 3, ALT, 1);
        var dropped = EvdevReader.class.getDeclaredMethod("dropped", int.class);
        dropped.setAccessible(true);
        dropped.invoke(reader, 3);
        expect("alt true", "switch 0", "alt false");
    }
}
