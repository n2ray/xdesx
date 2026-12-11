package io.github.n2ray.xdesx.input;

/**
 * How text goes to a target that is not Android (INPUT.md §5.3): a line break or a tab cannot be typed as text by
 * every target, so those become the keys instead - everything else is text.
 *
 * <p>It is here, apart from the bridge, because it is the half of the bridge a JVM test can hold: the other half is an
 * InputConnection. See lorie-app/src/test/textbridge.
 */
public final class TextEdits {
    private TextEdits() { }

    public static final int SCAN_ESC = 1, SCAN_BACKSPACE = 14, SCAN_TAB = 15, SCAN_ENTER = 28, SCAN_UP = 103,
        SCAN_LEFT = 105, SCAN_RIGHT = 106, SCAN_DOWN = 108, SCAN_HOME = 102, SCAN_END = 107, SCAN_PAGE_UP = 104,
        SCAN_PAGE_DOWN = 109, SCAN_DELETE = 111;

    public interface Out {
        void text(String s);
        /** A key pressed and let go (Linux key code): Backspace, Enter, Tab, Esc, arrows. */
        void tapKey(int scan);
    }

    /** New text for the target. Adjacent text goes out as one; a CRLF is one Enter. */
    public static void emit(String t, Out out) {
        int from = 0;
        for (int i = 0; i < t.length(); i++) {
            char c = t.charAt(i);
            if (c != '\n' && c != '\r' && c != '\t') continue;
            if (i > from) out.text(t.substring(from, i));
            if (c == '\t') out.tapKey(SCAN_TAB);
            else if (c == '\r' || i == 0 || t.charAt(i - 1) != '\r') out.tapKey(SCAN_ENTER);
            from = i + 1;
        }
        if (from == 0) {
            if (!t.isEmpty()) out.text(t);
        } else if (from < t.length()) {
            out.text(t.substring(from));
        }
    }
}
