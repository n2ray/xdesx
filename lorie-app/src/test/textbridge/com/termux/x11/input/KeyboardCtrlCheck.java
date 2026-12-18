package com.termux.x11.input;

/** Text an input method commits while the keyboard's Ctrl is held must reach X as text, and Ctrl must stay held. */
public final class KeyboardCtrlCheck {
    private static final StringBuilder sent = new StringBuilder();
    private static void expect(String want) {
        if (!sent.toString().equals(want)) throw new AssertionError("want " + want + ", sent " + sent);
        sent.setLength(0);
    }
    public static void main(String[] args) {
        KeyboardCtrl ctrl = new KeyboardCtrl((scan, down) -> sent.append(scan).append(down ? "+ " : "- "));
        Runnable text = () -> sent.append("s ");
        ctrl.without(text);
        expect("s ");
        // Ctrl+Space with a composition open: the commit comes in before Ctrl is let go
        ctrl.key(29, true);
        ctrl.without(() -> ctrl.without(text));
        expect("29+ 29- s 29+ ");
        ctrl.without(text);
        expect("29- s 29+ ");
        // Ctrl+C stays Ctrl+C, also right after such a text: C goes in with Ctrl down and nothing lifts it
        ctrl.key(46, true);
        ctrl.key(46, false);
        expect("46+ 46- ");
        ctrl.key(97, true);
        ctrl.key(29, false);
        ctrl.without(text);
        expect("97+ 29- 97- s 97+ ");
        ctrl.key(97, false);
        // Alt and Shift are none of its business: lifting Alt would end Alt+Tab
        ctrl.key(56, true);
        ctrl.without(text);
        expect("97- 56+ s ");
        try { ctrl.key(29, true); ctrl.without(() -> { throw new IllegalStateException(); }); }
        catch (IllegalStateException expected) {}
        expect("29+ 29- 29+ ");
        System.out.println("ok keyboard ctrl");
    }
}
