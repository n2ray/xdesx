package com.termux.x11;

import io.github.n2ray.xdesx.input.Caps;
import io.github.n2ray.xdesx.input.Input;
import io.github.n2ray.xdesx.input.WheelSteps;

/**
 * Every input device's way to the current target (INPUT.md §9 Router, phase 1: one content per screen).
 *
 * <ul>
 * <li>The target is whatever the host says at the moment of each event: never cached, so the switcher or a new
 * content takes over at once.</li>
 * <li>A press binds its device to the target it went to until everything that device holds is up (§0.5, §10 case
 * 19): a drag that started on an app ends on that app even if the switcher opened meanwhile.</li>
 * <li>Held keys and buttons are counted per device (§2), so cancel lets go of exactly what that device holds.</li>
 * <li>Semantic actions (§3.4) become keys for a whole desktop, and go to xdesx for a single app or window.</li>
 * </ul>
 *
 * No allocation per event. A device is used from one thread at a time (the phone's UI thread, or the network thread
 * of a receiver).
 */
final class Router {
    interface Host {
        /** The current target, null without a session. */
        InputSink current();
        /** An action xdesx does itself (Android apps, single windows, the switcher). The target it was meant for. */
        void hostAction(InputSink target, int action, int arg);
        /**
         * A click or a key that is not text: the caret on the target may have moved, so the text bridge forgets
         * (INPUT.md §5.3). Any thread; must not block.
         */
        default void caretMayMove() { }
        /** The content on the screen, under xdesx's own overlays (the switcher): whose 像平板 / 像电脑 counts. */
        default InputSink content() { return current(); }
        /** The user chose 像平板 for this content (§4, remembered per app). */
        default boolean tabletChosen(InputSink content) { return false; }
    }

    /** Kinds of touch surface (§1.2): blind (the phone's screen), looked at (a tablet receiver). */
    static final int BLIND = 0, LOOK = 1;

    /** Devices, §2's source device ids. */
    static final int PHONE_PAD = 0, PHONE_KEYS = 1, PHONE_MOUSE = 2, REMOTE = 3;
    private static final int DEVICES = 4, MAX_KEYS = 16;

    // Linux key codes used for actions on desktops
    static final int KEY_ESC = 1, KEY_MINUS = 12, KEY_EQUAL = 13, KEY_TAB = 15, KEY_W = 17, KEY_LEFTBRACE = 26,
        KEY_RIGHTBRACE = 27, KEY_LEFTCTRL = 29, KEY_D = 32, KEY_LEFTSHIFT = 42, KEY_LEFTALT = 56, KEY_F4 = 62,
        KEY_F11 = 87, KEY_RIGHTCTRL = 97, KEY_UP = 103, KEY_LEFT = 105, KEY_RIGHT = 106, KEY_DOWN = 108, KEY_LEFTMETA = 125, KEY_RIGHTMETA = 126;
    /**
     * The phone key row's keys named after a Mac's, above all key codes. A Mac gets exactly that key, not what it makes of
     * a PC keyboard's (INPUT.md §5.5). Anything else gets scan(): ⌘ is Ctrl there, so copy and paste are one key.
     */
    static final int MAC_OPTION = 0x1000 | KEY_LEFTALT, MAC_CONTROL = 0x1000 | KEY_LEFTCTRL, MAC_COMMAND = 0x2000 | KEY_LEFTCTRL;

    static int scan(int key) {
        return key & 0xfff;
    }

    static int macScan(int key) {
        return key == MAC_COMMAND ? KEY_LEFTMETA : scan(key);
    }

    private final Host host;
    private final Device[] devices = new Device[DEVICES];

    Router(Host host) {
        this.host = host;
        for (int i = 0; i < DEVICES; i++) devices[i] = new Device(i);
    }

    Device device(int id) {
        return devices[id];
    }

    /**
     * §4's one choice, derived for a kind of surface: 像平板 only for a target that takes touches (an Android app) and
     * that the user set so. Mouse-only targets (X, Mac) work 像电脑 everywhere in phase 1. The blind surface then
     * gives the target fingers around the cursor, a looked-at one passes its fingers on.
     */
    boolean likeTablet(int surface) {
        InputSink t = host.content();
        Caps c = t != null ? t.caps() : null;
        return c != null && c.touch && host.tabletChosen(t);
    }

    private static boolean modifier(int scan) {
        switch (scan(scan)) {
            case KEY_LEFTCTRL: case 97: case KEY_LEFTSHIFT: case 54: case KEY_LEFTALT: case 100: case KEY_LEFTMETA:
            case 126: case 58:
                return true;
            default:
                return false;
        }
    }

    /** Everything every device holds goes up: the session ended, the phone locked, a call came (§2 cancel). */
    void cancelAll() {
        for (Device d : devices) d.cancel();
    }

    /** One device's input. It is an InputSink, so code that sent to the target sends to this instead. */
    final class Device implements InputSink {
        final int id;
        /** Where everything goes while something is held; null when nothing is. */
        private InputSink bound;
        private int buttons;
        private final int[] keys = new int[MAX_KEYS];
        private int keyCount;
        /** Held app switching on a desktop: the modifier that is down, 0 when none. */
        private int switchModifier;
        private final WheelSteps wheel = new WheelSteps();
        /** This device's keyboard is a Mac keyboard (a receiver said KEYBOARD kind 1): its Command arrives as Meta. */
        private boolean macKeyboard;
        /** Which held Command keys went out as Ctrl (bit 0 left, bit 1 right), so their releases match. */
        private int metaAsCtrl;

        Device(int id) {
            this.id = id;
        }

        /** What kind of keyboard this device has, said by the receiver (WirelessDisplay KEYBOARD). Before its keys. */
        void setMacKeyboard(boolean mac) {
            macKeyboard = mac;
        }

        private boolean holding() {
            return buttons != 0 || keyCount > 0 || switchModifier != 0;
        }

        /** The target for this event. */
        private InputSink target() {
            InputSink b = bound;
            return b != null ? b : host.current();
        }

        private InputSink bindTo() {
            if (bound == null) bound = host.current();
            return bound;
        }

        private void unbindIfFree() {
            if (!holding()) bound = null;
        }

        @Override public Caps caps() {
            InputSink t = target();
            return t != null ? t.caps() : null;
        }

        @Override public void move(int dx, int dy) {
            InputSink t = target();
            if (t != null) t.move(dx, dy);
        }

        @Override public void moveToFraction(float x, float y) {
            InputSink t = target();
            if (t != null) t.moveToFraction(x, y);
        }

        @Override public void pointerGone() {
            InputSink t = target();
            if (t != null) t.pointerGone();
        }

        @Override public void browserLayout(String layout) {
            InputSink t = target();
            if (t != null) t.browserLayout(layout);
        }

        @Override public void touches(int action, int[] ids, float[] x, float[] y) {
            InputSink t = target();
            if (t != null) t.touches(action, ids, x, y);
        }

        @Override public void touchMode(boolean tablet) {
            InputSink t = target();
            if (t != null) t.touchMode(tablet);
        }

        @Override public void chooseApp(String key) {
            InputSink t = target();
            if (t != null) t.chooseApp(key);
        }

        @Override public void androidButton(int button) {
            if (button == Input.BACK || button == Input.HOME) action(button, 0);
            else {
                InputSink t = target();
                if (t != null) t.androidButton(button);
            }
        }

        @Override public void button(int button, boolean down) {
            int bit = button > 0 && button < 31 ? 1 << button : 0;
            InputSink t;
            if (down) {
                t = bindTo();
                buttons |= bit;
                host.caretMayMove();
            } else {
                t = target();
                buttons &= ~bit;
            }
            if (t != null) t.button(button, down);
            if (!down) unbindIfFree();
        }

        @Override public void click(int button) {
            host.caretMayMove();
            if (holding()) {
                // Bound: both halves go where the held things go
                InputSink t = bound;
                if (t != null) t.click(button);
                return;
            }
            InputSink t = host.current();
            if (t != null) t.click(button);
        }

        @Override public void scroll(int dy, int dx) {
            InputSink t = target();
            if (t != null) t.scroll(dy, dx);
        }

        /** Fine scrolling from a gesture; whole steps for a target that takes only those. */
        @Override public boolean scrollFine(float dy, float dx, int phase) {
            InputSink t = target();
            if (t == null) return true;
            if (phase == Input.BEGIN) wheel.clear();
            if (t.scrollFine(dy, dx, phase)) return true;
            if ((dx != 0 || dy != 0) && wheel.add(dx, dy)) t.scroll(wheel.y(), wheel.x());
            return true;
        }

        @Override public void key(int scan, boolean down) {
            // A Mac keyboard's Command comes as Meta (INPUT.md §5.5): for a non-Mac target it becomes Ctrl, as the
            // Mac receiver's own translation had it, so those targets see exactly what they saw before. A Mac target
            // gets the Meta untranslated (MacInput skips pcToMac for a Mac keyboard).
            // A release goes by what its press recorded even when the keyboard is no Mac one any more (a session that
            // ended with Command held resets the kind before the keys are released)
            if ((macKeyboard || !down && metaAsCtrl != 0) && (scan == KEY_LEFTMETA || scan == KEY_RIGHTMETA)) {
                // Decided at the press and kept for its release: a target change in between must not leave a
                // Ctrl down that is released as Meta
                int bit = scan == KEY_LEFTMETA ? 1 : 2;
                boolean asCtrl;
                if (down) {
                    InputSink t = target();
                    Caps c = t != null ? t.caps() : null;
                    asCtrl = c == null || !c.macKeys;
                    metaAsCtrl = asCtrl ? metaAsCtrl | bit : metaAsCtrl & ~bit;
                } else {
                    asCtrl = (metaAsCtrl & bit) != 0;
                    metaAsCtrl &= ~bit;
                }
                if (asCtrl) scan = scan == KEY_LEFTMETA ? KEY_LEFTCTRL : KEY_RIGHTCTRL;
            }
            InputSink t;
            if (down) {
                t = bindTo();
                boolean repeat = held(scan);
                addKey(scan);
                if (!modifier(scan) && !repeat) host.caretMayMove();
            } else {
                t = target();
                removeKey(scan);
            }
            if (t != null) t.key(scan, down);
            if (!down) unbindIfFree();
        }

        private boolean held(int scan) {
            for (int i = 0; i < keyCount; i++) if (keys[i] == scan) return true;
            return false;
        }

        /**
         * This key went down through this device and has not come up: its release belongs where the press went,
         * whatever the current target is by now (and even if nothing is forwarded any more).
         */
        boolean holdsKey(int scan) {
            return held(scan);
        }

        /** Some key down on this device is this key code off a Mac: Ctrl, ⌘ and ⌃ are one key there. */
        boolean holdsScan(int scan) {
            for (int i = 0; i < keyCount; i++) if (scan(keys[i]) == scan) return true;
            return false;
        }

        /** For the log: the target this device is bound to by what it holds, null when free. */
        InputSink boundTo() {
            return bound;
        }

        /** Any button of this device is down. */
        boolean holdsButtons() {
            return buttons != 0;
        }

        /** The same for a button (X numbered). */
        boolean holdsButton(int button) {
            return button > 0 && button < 31 && (buttons & 1 << button) != 0;
        }

        private void addKey(int scan) {
            for (int i = 0; i < keyCount; i++) if (keys[i] == scan) return;
            if (keyCount < MAX_KEYS) keys[keyCount++] = scan;
        }

        private void removeKey(int scan) {
            for (int i = 0; i < keyCount; i++) {
                if (keys[i] != scan) continue;
                keys[i] = keys[--keyCount];
                return;
            }
        }

        @Override public void tapKey(int scan) {
            InputSink t = target();
            if (t != null) t.tapKey(scan);
        }

        @Override public void text(String s) {
            InputSink t = target();
            if (t != null) t.text(s);
        }

        @Override public boolean takesRepeats() {
            InputSink t = target();
            return t != null && t.takesRepeats();
        }

        @Override public boolean anyThread() {
            InputSink t = target();
            return t != null && t.anyThread();
        }

        /** §2 cancel: what this device holds goes up where it went down. A drag stops where it is. */
        void cancel() {
            InputSink t = bound;
            if (t != null) {
                for (int b = 1; b < 31; b++) if ((buttons & 1 << b) != 0) t.button(b, false);
                while (keyCount > 0) t.key(keys[--keyCount], false);
                if (switchModifier != 0) t.gestureKey(switchModifier, false);
            }
            buttons = 0;
            keyCount = 0;
            metaAsCtrl = 0; // what it recorded went up above; a Meta pressed later must not be released as Ctrl
            switchModifier = 0;
            bound = null;
        }

        /** A semantic action (§3.4): keys for a whole desktop, xdesx's own work for an app or a window. */
        void action(int action, int arg) {
            action(target(), action, arg);
        }

        /** Four-finger navigation addresses the desktop itself, including a Mac inside an X window. */
        void desktopGesture(InputSink desktop, int action, int arg) {
            if (action == Input.HOME && desktop.caps() == Caps.MAC_DESKTOP) {
                // App Exposé: show just this application's windows.
                combo(desktop, KEY_LEFTCTRL, KEY_DOWN);
                return;
            }
            action(desktop, action, arg);
        }

        private void action(InputSink t, int action, int arg) {
            if (action == Input.SWITCH_APP && switchModifier != 0) t = bound;
            Caps c = t != null ? t.caps() : null;
            if (t == null || c == null || c.scope != Caps.DESKTOP || !macAwareAction(t, c, action, arg)) {
                host.hostAction(t, action, arg);
            }
        }

        /** desktopAction's keys are a Mac's own for a Mac (⌘ as Meta): MacInput must not swap Ctrl and ⌘ on them again. */
        private boolean macAwareAction(InputSink t, Caps c, int action, int arg) {
            MacInput m = c.macKeys && t instanceof MacInput ? (MacInput) t : null;
            if (m != null) m.semanticKeys(true);
            try {
                return desktopAction(t, c, action, arg);
            } finally {
                if (m != null) m.semanticKeys(false);
            }
        }

        private boolean desktopAction(InputSink t, Caps c, int action, int arg) {
            boolean mac = c.macKeys;
            switch (action) {
                case Input.BACK:
                    combo(t, mac ? KEY_LEFTMETA : KEY_LEFTALT, mac ? KEY_LEFTBRACE : KEY_LEFT);
                    return true;
                case Input.FORWARD:
                    combo(t, mac ? KEY_LEFTMETA : KEY_LEFTALT, mac ? KEY_RIGHTBRACE : KEY_RIGHT);
                    return true;
                case Input.HOME:
                    // Show the desktop: XFCE's default Ctrl+Alt+D; a Mac's F11
                    if (mac) t.tapKey(KEY_F11);
                    else {
                        t.key(KEY_LEFTCTRL, true);
                        combo(t, KEY_LEFTALT, KEY_D);
                        t.key(KEY_LEFTCTRL, false);
                    }
                    return true;
                case Input.OVERVIEW:
                    // Mission Control on a Mac (Ctrl+Up). The X desktop's overview is xdesx's switcher (DISPLAY.md)
                    if (!mac) return false;
                    combo(t, KEY_LEFTCTRL, KEY_UP);
                    return true;
                case Input.SWITCH_APP:
                    switchApp(t, mac ? KEY_LEFTMETA : KEY_LEFTALT, arg);
                    return true;
                case Input.ZOOM:
                    if (mac) combo(t, KEY_LEFTMETA, arg > 0 ? KEY_EQUAL : KEY_MINUS);
                    else {
                        t.key(KEY_LEFTCTRL, true);
                        t.scroll(arg > 0 ? -1 : 1, 0);
                        t.key(KEY_LEFTCTRL, false);
                    }
                    return true;
                case Input.CLOSE_WINDOW:
                    combo(t, mac ? KEY_LEFTMETA : KEY_LEFTALT, mac ? KEY_W : KEY_F4);
                    return true;
                case Input.FULLSCREEN:
                    t.tapKey(KEY_F11);
                    return true;
                default:
                    return false;
            }
        }

        private void combo(InputSink t, int modifier, int key) {
            t.gestureKey(modifier, true);
            t.gestureTap(key);
            t.gestureKey(modifier, false);
        }

        /**
         * "Held" switching (§3.4): the modifier stays down while the fingers do, each step is a Tab (Shift+Tab back),
         * lifting lets go. arg 0 is the end.
         */
        private void switchApp(InputSink t, int modifier, int arg) {
            if (arg == 0) {
                if (switchModifier != 0) t.gestureKey(switchModifier, false);
                switchModifier = 0;
                unbindIfFree();
                return;
            }
            if (switchModifier == 0) {
                bound = t;
                switchModifier = modifier;
                t.gestureKey(modifier, true);
            }
            if (arg < 0) t.gestureKey(KEY_LEFTSHIFT, true);
            t.gestureTap(KEY_TAB);
            if (arg < 0) t.gestureKey(KEY_LEFTSHIFT, false);
        }
    }
}
