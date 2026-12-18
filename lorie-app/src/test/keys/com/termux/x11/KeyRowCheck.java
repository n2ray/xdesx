package com.termux.x11;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** The phone key row's Mac keys on their way through the Router, and what each target makes of them. */
public final class KeyRowCheck {
    private static final List<String> sent = new ArrayList<>();
    private static final List<Boolean> heldAtRelease = new ArrayList<>();
    private static int moved;
    private static InputSink target;
    private static Router.Device keys;

    private static final class Sink implements InputSink {
        @Override public void move(int dx, int dy) { }
        @Override public void button(int button, boolean down) { }
        @Override public void click(int button) { }
        @Override public void scroll(int dy, int dx) { }
        @Override public void key(int key, boolean down) {
            if (!down) heldAtRelease.add(keys.holdsScan(Router.scan(key)));
            sent.add((down ? "+" : "-") + Router.macScan(key) + "/" + Router.scan(key));
        }
        @Override public void tapKey(int scan) { }
        @Override public void text(String s) { }
    }

    private static void expect(Object actual, Object wanted) {
        if (!wanted.equals(actual)) throw new AssertionError("got " + actual + ", not " + wanted);
    }

    public static void main(String[] args) {
        target = new Sink();
        Router router = new Router(new Router.Host() {
            @Override public InputSink current() { return target; }
            @Override public void hostAction(InputSink t, int action, int arg) { }
            @Override public void caretMayMove() { moved++; }
        });
        keys = router.device(Router.PHONE_KEYS);
        keys.key(Router.MAC_COMMAND, true);
        keys.key(Router.MAC_OPTION, true);
        keys.key(Router.MAC_CONTROL, true);
        expect(moved, 0);
        expect(keys.holdsKey(Router.MAC_OPTION) && !keys.holdsKey(56), true);
        keys.key(46, true);
        expect(moved, 1);
        keys.key(46, false);
        keys.key(Router.MAC_OPTION, false);
        keys.cancel();
        // Mac key / key elsewhere: Command, Option, Control, C
        expect(sent, Arrays.asList("+125/29", "+56/56", "+29/29", "+46/46", "-46/46", "-56/56", "-29/29", "-125/29"));
        expect(keys.boundTo() == null, true);

        // Copy tapped while Ctrl is latched: off a Mac both are Ctrl, and it stays down until the last one is up
        keys.key(29, true);
        keys.key(Router.MAC_COMMAND, true);
        keys.key(Router.MAC_COMMAND, false);
        expect(keys.holdsScan(29), true);
        keys.key(Router.MAC_CONTROL, true);
        heldAtRelease.clear();
        target = null;
        keys.cancel();
        expect(heldAtRelease, Arrays.asList(true, false));
        System.out.println("KeyRowCheck ok");
    }
}
