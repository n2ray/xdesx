package android.view;

public class InputDevice {
    public static final int KEYBOARD_TYPE_ALPHABETIC = 2, SOURCE_KEYBOARD = 0x101;
    private static final InputDevice ONLY = new InputDevice();
    public static int[] getDeviceIds() { return new int[]{7}; }
    public static InputDevice getDevice(int id) { return ONLY; }
    public int getId() { return 7; }
    public String getName() { return "keyboard"; }
    public boolean isExternal() { return true; }
    public boolean isVirtual() { return false; }
    public int getKeyboardType() { return KEYBOARD_TYPE_ALPHABETIC; }
    public KeyCharacterMap getKeyCharacterMap() { return new KeyCharacterMap(); }
    public int getKeyCodeForKeyLocation(int code) { return code; }
}
