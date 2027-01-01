// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

/** Immutable bindings. Native buttons use their absolute Xbox report bits. */
final class GamepadBinding {
    static final String[] KEYS = {
        "Esc","1","2","3","4","5","6","7","8","9","0","-","=","⌫","Tab",
        "Q","W","E","R","T","Y","U","I","O","P","[","]","Enter","Ctrl",
        "A","S","D","F","G","H","J","K","L",";","'","`","Shift","\\",
        "Z","X","C","V","B","N","M",",",".","/","", "", "Alt","Space",
        "Caps","F1","F2","F3","F4","F5","F6","F7","F8","F9","F10"
    };
    static final String[] EXTRA = {"F11","F12","Home","↑","PgUp","←","→","End","↓","PgDn","Ins","Del"};
    private static final int[] EXTRA_SCAN = {87,88,102,103,104,105,106,107,108,109,110,111};
    static final String[] MODIFIERS = {"Ctrl","Shift","Alt"};
    static final int HID=0, CHORD=1, DIRECTIONS=2, LOOK=3, TOUCH=4;
    static final GamepadBinding ORIGINAL = new GamepadBinding(HID,"");
    static final GamepadBinding WASD = new GamepadBinding(DIRECTIONS,"WASD",17,32,31,30);
    static final GamepadBinding ARROWS = new GamepadBinding(DIRECTIONS,"↑→↓←",103,106,108,105);
    static final GamepadBinding MOUSE = new GamepadBinding(LOOK,"↔");
    static final String[] MOUSE_BUTTONS={"M1","M2","M3"};

    final int kind, mask;
    final String label;
    final int[] scans;
    final float x, y, radius, aspect;

    private GamepadBinding(int kind, String label, int... keys) {
        this.kind=kind;
        mask=0;
        this.label=label;
        scans=keys;
        x=y=radius=aspect=0;
    }

    private GamepadBinding(int buttons) {
        kind=HID;
        mask=buttons;
        label=GamepadLayout.buttonNames(buttons);
        scans=null;
        x=y=radius=aspect=0;
    }

    static GamepadBinding pad(int mask) {
        if (mask==0 || (mask & ~GamepadLayout.PAD_MASK)!=0 || Integer.bitCount(mask)>4)
            throw new IllegalArgumentException("Invalid gamepad buttons");
        return new GamepadBinding(mask);
    }

    /** Radius is a fraction of content height. Aspect is captured at calibration, never inferred on import. */
    GamepadBinding(float x, float y, float radius, float aspect) {
        if (!(x>=0 && x<=1 && y>=0 && y<=1 && radius>=0 && radius<=1 && aspect>0 && aspect<=20))
            throw new IllegalArgumentException("Invalid touch target");
        kind=TOUCH;
        mask=0;
        label="⊕";
        scans=null;
        this.x=x;
        this.y=y;
        this.radius=radius;
        this.aspect=aspect;
    }

    boolean matches(float currentAspect) {
        return kind!=TOUCH || Math.abs(currentAspect-aspect) <= aspect * 0.02f;
    }

    private static int scan(String key) {
        if (!key.isEmpty()) {
            for (int i=0;i<KEYS.length;i++) if (KEYS[i].equals(key)) return i+1;
            for (int i=0;i<EXTRA.length;i++) if (EXTRA[i].equals(key)) return EXTRA_SCAN[i];
            for (int i=0;i<MOUSE_BUTTONS.length;i++) if (MOUSE_BUTTONS[i].equals(key)) return -i-1;
        }
        throw new IllegalArgumentException("Unknown key");
    }

    static GamepadBinding chord(String label) {
        String[] parts=label.split("\\+", -1);
        if (parts.length>4) throw new IllegalArgumentException("Too many keys");
        int[] scans=new int[parts.length];
        for (int i=0;i<scans.length;i++) {
            int code=scan(parts[i]);
            if (i<scans.length-1 && code!=29 && code!=42 && code!=56)
                throw new IllegalArgumentException("Not a modifier");
            scans[i]=code;
        }
        return new GamepadBinding(CHORD,label,scans);
    }

    String serialize() {
        if (mask!=0) return "#"+mask;
        return kind==TOUCH ? "@"+x+","+y+","+radius+","+aspect : label;
    }

    static GamepadBinding parse(String value) {
        if (value.isEmpty()) return ORIGINAL;
        if (value.startsWith("#")) return pad(Integer.parseInt(value.substring(1)));
        if (value.equals(WASD.label)) return WASD;
        if (value.equals(ARROWS.label)) return ARROWS;
        if (value.equals(MOUSE.label)) return MOUSE;
        if (value.startsWith("@")) {
            String[] fields=value.substring(1).split(",", -1);
            if (fields.length!=4) throw new IllegalArgumentException("Incomplete touch target");
            return new GamepadBinding(Float.parseFloat(fields[0]),Float.parseFloat(fields[1]),
                    Float.parseFloat(fields[2]),Float.parseFloat(fields[3]));
        }
        return chord(value);
    }
}
