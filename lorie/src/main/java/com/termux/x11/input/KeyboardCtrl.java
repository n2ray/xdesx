package com.termux.x11.input;

import java.util.TreeSet;

/**
 * The Ctrl keys a hardware keyboard holds down in X. An input method commits finished text, also while Ctrl is still
 * held: Ctrl+Space with a composition open, or a letter it answers after the next Ctrl went down. X would read that
 * text as shortcuts (an s as Ctrl+S), so Ctrl goes up around it. A Ctrl latched on the phone's key row is not in here:
 * that one is meant to turn the next letter into a shortcut.
 */
public final class KeyboardCtrl {
    public interface Keys { void key(int scan, boolean down); }

    private final Keys keys;
    private TreeSet<Integer> held = new TreeSet<>();

    public KeyboardCtrl(Keys keys) { this.keys = keys; }

    public void key(int scan, boolean down) {
        if (scan == 29 || scan == 97) {
            if (down) held.add(scan);
            else held.remove(scan);
        }
        keys.key(scan, down);
    }

    public void without(Runnable text) {
        TreeSet<Integer> lifted = held;
        held = new TreeSet<>(); // a nested call lifts nothing again
        for (int scan : lifted) keys.key(scan, false);
        try { text.run(); }
        finally {
            for (int scan : lifted) keys.key(scan, true);
            held = lifted;
        }
    }
}
