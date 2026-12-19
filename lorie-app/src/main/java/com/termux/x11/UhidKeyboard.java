package com.termux.x11;

import android.util.Log;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * A keyboard made in the kernel while a browser has taken over: Android then treats the session as one with a real
 * keyboard, so the input method shows candidates and no soft keyboard, and characters are looked up in a layout of the
 * right language. Keys are typed on it rather than injected: an injected key is read with the virtual keyboard's US layout,
 * and system shortcuts such as Ctrl+Space ignore it. Runs in the shell-user process, which may write to /dev/uhid. It goes
 * away when closed or when the process ends.
 */
final class UhidKeyboard {
    /** EvdevReader and InputInjector tell it from a keyboard that is really plugged in by this name. */
    static final String NAME = "xdesx Web Keyboard";

    private static final String TAG = "XdesxInjector";
    private static final int UHID_DESTROY = 1, UHID_CREATE2 = 11, UHID_INPUT2 = 12, EVENT_SIZE = 4380, BUS_USB = 3, REPORT_SIZE = 8;
    private static final int APPEAR_TRIES = 40, APPEAR_STEP_MS = 50;
    private static final int VENDOR = 0x1209, PRODUCT_BASE = 0x7d00;
    /** A standard boot keyboard. */
    private static final int[] DESCRIPTOR = {
        0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
        0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
        0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65,
        0x81, 0x00, 0xC0,
    };

    private final FileOutputStream out;
    private final String layout;
    static final String WINDOW_NAME = "xdesx Window Keyboard";
    private String routedPort;
    private int relayId=-1;
    private static final java.util.concurrent.atomic.AtomicInteger made = new java.util.concurrent.atomic.AtomicInteger();
    boolean matches(InputDevice source,int display) {
        InputDevice relay=InputDevice.getDevice(relayId);
        if (relay==null || !WINDOW_NAME.equals(relay.getName())) return false;
        try {
            return (int)InputDevice.class.getMethod("getAssociatedDisplayId").invoke(relay)==display &&
                    sameLayout(source,relay);
        } catch (ReflectiveOperationException e) { return false; }
    }
    private Object inputService;

    static boolean owned(String name) {
        return NAME.equals(name) || WINDOW_NAME.equals(name);
    }

    static UhidKeyboard window(InputDevice source, int display) {
        UhidKeyboard result = null;
        String port = "xdesx/window/" + android.os.Process.myPid() + "/" + display + "/" + source.getId() + "/" + made.incrementAndGet();
        Object service = null;
        boolean associated = false;
        try {
            android.view.Display target = AppDisplay.shellContext()
                .getSystemService(android.hardware.display.DisplayManager.class).getDisplay(display);
            if (target == null) return null;
            String uuid = (String) android.view.Display.class.getMethod("getUniqueId").invoke(target);
            android.os.IBinder binder = (android.os.IBinder)Class.forName("android.os.ServiceManager")
                .getMethod("getService",String.class).invoke(null,"input");
            service = Class.forName("android.hardware.input.IInputManager$Stub")
                .getMethod("asInterface",android.os.IBinder.class).invoke(null,binder);
            inputApi().getMethod("addUniqueIdAssociationByPort",String.class,String.class).invoke(service,port,uuid);
            associated = true;
            // Keep the same vendor/product for Android's per-keyboard layout selection.
            // The relay has no independent country preference. Verify Android's
            // selected layout against the source before forwarding any keys.
            result = create("physical", WINDOW_NAME, port, source);
            if (result == null) return null;
            long end = android.os.SystemClock.uptimeMillis()+1500;
            do {
                for (int id : InputDevice.getDeviceIds()) {
                    InputDevice d=InputDevice.getDevice(id);
                    if (d != null && WINDOW_NAME.equals(d.getName()) &&
                        (int)InputDevice.class.getMethod("getAssociatedDisplayId").invoke(d)==display &&
                        sameLayout(source,d)) {
                        result.relayId=id;
                        result.routedPort=port;
                        result.inputService=service;
                        return result;
                    }
                }
                Thread.sleep(25);
            } while (android.os.SystemClock.uptimeMillis()<end);
            Log.w(TAG,"window keyboard layout or display mismatch");
        } catch (Exception e) {
            Log.w(TAG,"window keyboard unavailable",e);
        } finally {
            if (result==null || result.routedPort==null) {
                if (result!=null) result.close();
                if (associated) removePort(service,port);
            }
        }
        return null;
    }

    private static Class<?> inputApi() throws ClassNotFoundException {
        return Class.forName("android.hardware.input.IInputManager");
    }

    private static void removePort(Object service,String port) {
        try { inputApi().getMethod("removeUniqueIdAssociationByPort",String.class).invoke(service,port); }
        catch (ReflectiveOperationException e) { Log.w(TAG,"release window keyboard association",e); }
    }

    private static boolean sameLayout(InputDevice src,InputDevice dst) {
        for (int key : InputInjector.KEYS.values()) {
            if (src.getKeyCodeForKeyLocation(key)!=dst.getKeyCodeForKeyLocation(key)) return false;
            for (int[] level:LEVELS)
                if (src.getKeyCharacterMap().get(key,level[0])!=dst.getKeyCharacterMap().get(key,level[0])) return false;
        }
        return true;
    }

    private UhidKeyboard(FileOutputStream out, String layout) {
        this.out = out;
        this.layout = layout;
    }

    String layout() {
        return layout;
    }

    /** HID country code, from which Android picks the layout. */
    private static int country(String layout) {
        switch (layout) {
            case "de": return 9;
            case "fr": return 8;
            case "it": return 14;
            case "es": return 25;
            case "gb": return 32;
            default: return 33;
        }
    }

    private static void string(ByteBuffer b, String s, int size) {
        byte[] t = s.getBytes(java.nio.charset.StandardCharsets.UTF_8);
        b.put(t);
        b.position(b.position() + size - t.length);
    }

    /** Null when the system does not allow it: keys still work, with the virtual keyboard's layout. */
    static UhidKeyboard create(String layout) {
        return create(layout, NAME, "xdesx/web", null);
    }

    private static UhidKeyboard create(String layout,String name,String port,InputDevice source) {
        FileOutputStream out = null;
        try {
            out = new FileOutputStream("/dev/uhid");
            int country = source == null ? country(layout) : 0;
            ByteBuffer b = ByteBuffer.allocate(EVENT_SIZE).order(ByteOrder.LITTLE_ENDIAN);
            b.putInt(UHID_CREATE2);
            string(b, name, 128);
            string(b, port, 64);
            string(b, source==null ? "xdesk-web-" + layout : port, 64);
            b.putShort((short) DESCRIPTOR.length);
            b.putShort((short) BUS_USB);
            b.putInt(source==null ? VENDOR : source.getVendorId());
            // Android remembers a layout per product, and this one must not carry over to another language
            b.putInt(source==null ? PRODUCT_BASE + country : source.getProductId());
            b.putInt(1);
            b.putInt(country);
            for (int v : DESCRIPTOR) b.put((byte) v);
            out.write(b.array());
            Log.i(TAG, name + " layout hint " + layout);
            // What is typed next needs it, and it takes Android a moment
            for (int i = 0; source==null && i < APPEAR_TRIES && InputInjector.physicalKeyboard() == null; i++) Thread.sleep(APPEAR_STEP_MS);
            Thread.sleep(APPEAR_STEP_MS);
            return new UhidKeyboard(out, layout);
        } catch (IOException | SecurityException | InterruptedException e) {
            Log.w(TAG, "no web keyboard", e);
            if (out != null) try {
                out.close();
            } catch (IOException ignored) { }
            return null;
        }
    }

    /** Linux key code → HID usage. */
    private static final int[] USAGE = new int[128];
    private static final HashMap<Integer, Integer> MODIFIER_OF_SCAN = new HashMap<>();

    private static void usage(int... pairs) {
        for (int i = 0; i < pairs.length; i += 2) USAGE[pairs[i]] = pairs[i + 1];
    }

    static {
        usage(30, 4, 48, 5, 46, 6, 32, 7, 18, 8, 33, 9, 34, 10, 35, 11, 23, 12, 36, 13, 37, 14, 38, 15, 50, 16, 49, 17, 24, 18, 25, 19,
            16, 20, 19, 21, 31, 22, 20, 23, 22, 24, 47, 25, 17, 26, 45, 27, 21, 28, 44, 29);
        for (int i = 2; i <= 11; i++) USAGE[i] = 0x1E + i - 2;
        usage(28, 0x28, 1, 0x29, 14, 0x2A, 15, 0x2B, 57, 0x2C, 12, 0x2D, 13, 0x2E, 26, 0x2F, 27, 0x30, 43, 0x32, 39, 0x33, 40, 0x34,
            41, 0x35, 51, 0x36, 52, 0x37, 53, 0x38, 58, 0x39, 87, 0x44, 88, 0x45, 99, 0x46, 70, 0x47, 119, 0x48, 110, 0x49, 102, 0x4A,
            104, 0x4B, 111, 0x4C, 107, 0x4D, 109, 0x4E, 106, 0x4F, 105, 0x50, 108, 0x51, 103, 0x52, 69, 0x53, 98, 0x54, 55, 0x55,
            74, 0x56, 78, 0x57, 96, 0x58, 79, 0x59, 80, 0x5A, 81, 0x5B, 75, 0x5C, 76, 0x5D, 77, 0x5E, 71, 0x5F, 72, 0x60, 73, 0x61,
            82, 0x62, 83, 0x63, 86, 0x64, 127, 0x65);
        for (int i = 0; i < 10; i++) USAGE[59 + i] = 0x3A + i;
        int[][] modifiers = {{29, 0x01}, {42, 0x02}, {56, 0x04}, {125, 0x08}, {97, 0x10}, {54, 0x20}, {100, 0x40}, {126, 0x80}};
        for (int[] m : modifiers) MODIFIER_OF_SCAN.put(m[0], m[1]);
    }

    private int modifiers;
    private final ArrayList<Integer> pressed = new ArrayList<>();
    private final HashMap<Character, int[]> keysOfChar = new HashMap<>();
    private int mappedDevice = -1;
    /** Android meta state and the HID modifier bits for it: none, Shift, AltGr, Shift+AltGr. */
    private static final int[][] LEVELS = {
        {0, 0},
        {KeyEvent.META_SHIFT_ON | KeyEvent.META_SHIFT_LEFT_ON, 0x02},
        {KeyEvent.META_ALT_ON | KeyEvent.META_ALT_RIGHT_ON, 0x40},
        {KeyEvent.META_SHIFT_ON | KeyEvent.META_SHIFT_LEFT_ON | KeyEvent.META_ALT_ON | KeyEvent.META_ALT_RIGHT_ON, 0x42},
    };

    private void report(int mods, List<Integer> keys) {
        ByteBuffer b = ByteBuffer.allocate(4 + 2 + REPORT_SIZE).order(ByteOrder.LITTLE_ENDIAN);
        b.putInt(UHID_INPUT2);
        b.putShort((short) REPORT_SIZE);
        b.put((byte) mods);
        b.put((byte) 0);
        for (int i = 0; i < Math.min(keys.size(), 6); i++) b.put((byte) (int) keys.get(i));
        try {
            out.write(b.array());
        } catch (IOException e) {
            Log.w(TAG, "web keyboard report", e);
        }
    }

    /** Pressed on this keyboard, as if by hand: Android handles it as any key of a real keyboard. */
    void key(int scan, boolean down) {
        Integer bit = MODIFIER_OF_SCAN.get(scan);
        if (bit != null) {
            modifiers = down ? modifiers | bit : modifiers & ~bit;
        } else {
            int usage = scan >= 0 && scan < USAGE.length ? USAGE[scan] : 0;
            if (usage == 0) return;
            pressed.remove((Integer) usage);
            if (down) pressed.add(usage);
        }
        report(modifiers, pressed);
    }

    /**
     * Which key and modifiers make each character on this keyboard's layout, read off its real keys. KeyCharacterMap.getEvents
     * would answer with keys no keyboard has, such as KEYCODE_POUND for #. Lowest code first, so the main keys before the keypad.
     */
    private void mapKeys(InputDevice keyboard) {
        if (mappedDevice == keyboard.getId()) return;
        mappedDevice = keyboard.getId();
        keysOfChar.clear();
        KeyCharacterMap map = keyboard.getKeyCharacterMap();
        for (Map.Entry<Integer, Integer> e : new TreeMap<>(InputInjector.KEYS).entrySet()) {
            int scan = e.getKey();
            int usage = scan < USAGE.length ? USAGE[scan] : 0;
            if (usage == 0) continue;
            // Two keys share the place BACKSLASH on a US keyboard, and the system answers for just the other one
            int produced = scan == 43 ? e.getValue() : keyboard.getKeyCodeForKeyLocation(e.getValue());
            int keyCode = produced != KeyEvent.KEYCODE_UNKNOWN ? produced : e.getValue();
            for (int[] level : LEVELS) {
                int c = map.get(keyCode, level[0]);
                if (c > 0) keysOfChar.putIfAbsent((char) c, new int[]{usage, level[1]});
            }
        }
    }

    /** Whether the layout has a key for every character. */
    boolean types(String s, InputDevice keyboard) {
        if (keyboard == null) return false;
        mapKeys(keyboard);
        for (int i = 0; i < s.length(); i++) if (!keysOfChar.containsKey(s.charAt(i))) return false;
        return true;
    }

    /** Types the keys that make this text in the layout. Returns how many characters it has no key for. */
    int text(String s, InputDevice keyboard) {
        if (keyboard == null) return s.length();
        mapKeys(keyboard);
        int dropped = 0;
        for (int i = 0; i < s.length(); i++) {
            int[] key = keysOfChar.get(s.charAt(i));
            if (key == null) {
                dropped++;
                continue;
            }
            int usage = key[0], mods = key[1];
            report(mods, Collections.singletonList(usage));
            report(mods, Collections.emptyList());
            report(modifiers, pressed);
        }
        return dropped;
    }

    static boolean supports(int scan) {
        return MODIFIER_OF_SCAN.containsKey(scan) || (scan>=0 && scan<USAGE.length && USAGE[scan]!=0);
    }

    void close() {
        try {
            ByteBuffer b = ByteBuffer.allocate(EVENT_SIZE).order(ByteOrder.LITTLE_ENDIAN);
            b.putInt(UHID_DESTROY);
            out.write(b.array());
        } catch (IOException e) {
            Log.w(TAG, "web keyboard not destroyed", e);
        }
        if (routedPort!=null) removePort(inputService,routedPort);
        try {
            out.close();
        } catch (IOException ignored) { }
    }
}
