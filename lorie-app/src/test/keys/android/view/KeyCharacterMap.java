package android.view;

/** A US layout, as far as the check types. */
public class KeyCharacterMap {
    public int get(int code, int meta) {
        boolean shift = (meta & KeyEvent.META_SHIFT_ON) != 0;
        return code >= KeyEvent.KEYCODE_A && code <= KeyEvent.KEYCODE_Z ? (shift ? 'A' : 'a') + code - KeyEvent.KEYCODE_A : 0;
    }
}
