package android.view;

/** What DesktopInput uses of it, with Android's values. */
public class KeyEvent {
    public static final int ACTION_DOWN = 0, ACTION_UP = 1, FLAG_CANCELED = 0x20;
    public static final int KEYCODE_UNKNOWN = 0, KEYCODE_A = 29, KEYCODE_C = 31, KEYCODE_Q = 45, KEYCODE_E = 33, KEYCODE_Z = 54,
            KEYCODE_SHIFT_LEFT = 59, KEYCODE_SHIFT_RIGHT = 60, KEYCODE_TAB = 61, KEYCODE_SPACE = 62, KEYCODE_CTRL_LEFT = 113,
            KEYCODE_NUMPAD_0 = 144, KEYCODE_NUMPAD_RIGHT_PAREN = 163;
    public static final int META_SHIFT_ON = 1, META_ALT_ON = 2, META_ALT_LEFT_ON = 0x10, META_ALT_RIGHT_ON = 0x20,
            META_SHIFT_LEFT_ON = 0x40, META_SHIFT_RIGHT_ON = 0x80, META_CTRL_ON = 0x1000, META_CTRL_LEFT_ON = 0x2000,
            META_META_ON = 0x10000, META_CAPS_LOCK_ON = 0x100000;
    public static final int META_SHIFT_MASK = 0xc1, META_ALT_MASK = 0x32;

    private final int action, repeat, flags, scan;
    public KeyEvent(long down, long time, int action, int code, int repeat, int meta, int device, int scan, int flags, int source) {
        this(action, repeat, flags, scan);
    }
    private KeyEvent(int action, int repeat, int flags, int scan) {
        this.action = action;
        this.repeat = repeat;
        this.flags = flags;
        this.scan = scan;
    }
    public static KeyEvent changeAction(KeyEvent e, int action) { return new KeyEvent(action, e.repeat, e.flags, e.scan); }
    public static KeyEvent changeFlags(KeyEvent e, int flags) { return new KeyEvent(e.action, e.repeat, flags, e.scan); }
    public static KeyEvent changeTimeRepeat(KeyEvent e, long time, int repeat) { return new KeyEvent(e.action, repeat, e.flags, e.scan); }
    public int getAction() { return action; }
    public int getRepeatCount() { return repeat; }
    public int getFlags() { return flags; }
    public int getScanCode() { return scan; }
}
