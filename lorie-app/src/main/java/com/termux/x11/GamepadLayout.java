// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The on-screen gamepad's layout (GAMEPAD.md §6.3), after nx2android's: a control's centre is x screen heights from its
 * anchor (the left edge, the middle or the right edge, so a thumb reaches as far from the edge on any width) and y of the
 * screen's height down; sizes are in screen heights, so round controls stay round. A layout keeps, per control, where the
 * player put it (as fractions of the width and height), its size factor and whether it is hidden. No View in here.
 */
final class GamepadLayout {
    static final int STICK_L = 0, STICK_R = 1, DPAD = 2, BUTTON = 3, TRIGGER = 4, MENU = 5;

    /** Button numbers (GAMEPAD.md §4): bit n-1 of the state. */
    static final int A = 1, B = 2, X = 4, Y = 5, LB = 7, RB = 8, L2 = 9, R2 = 10, BACK = 11, START = 12, HOME = 13, L3 = 14, R3 = 15;
    static final int XBOX=0, SWITCH=1, PS=2;
    static final int[] PAD_BUTTONS={A,B,X,Y,LB,RB,L2,R2,BACK,START,HOME,L3,R3};
    static final int PAD_MASK;
    static {
        int mask=0;
        for (int button:PAD_BUTTONS) mask |= 1 << (button-1);
        PAD_MASK=mask;
    }
    // Indexed by physical Xbox position. HID usages 3 and 6 are unused.
    private static final String[][] CAPS={
        {"","A","B","","X","Y","","LB","RB","LT","RT","⧉","≡","⌂","L3","R3"},
        {"","B","A","","Y","X","","L","R","ZL","ZR","−","＋","⌂","L3","R3"},
        {"","×","○","","□","△","","L1","R1","L2","R2","Share","Options","PS","L3","R3"}
    };

    static final class Control {
        final String id, label;
        final int kind, button;
        final float anchor, x, y, w, h;

        Control(String id, int kind, float anchor, float x, float y, float w, float h, int button, String label) {
            this.id = id;
            this.kind = kind;
            this.anchor = anchor;
            this.x = x;
            this.y = y;
            this.w = w;
            this.h = h;
            this.button = button;
            this.label = label;
        }

        boolean round() {
            return w == h || kind == MENU;
        }

        boolean extra() { return kind==BUTTON && button==0; }

        boolean directional() { return kind==STICK_L || kind==STICK_R || kind==DPAD; }

        boolean face() {
            return kind == BUTTON && (button == A || button == B || button == X || button == Y);
        }
    }

    /** Laid out on a 20:9 phone held sideways, where a face button is about 10 mm. The face buttons in the Xbox places: Y up, X left, B right, A down. */
    static final Control[] CONTROLS = {
        new Control("stick_l", STICK_L, 0, 0.32f, 0.60f, 0.44f, 0.44f, 0, ""),
        new Control("dpad", DPAD, 0, 0.78f, 0.80f, 0.32f, 0.32f, 0, ""),
        new Control("stick_r", STICK_R, 1, -0.80f, 0.80f, 0.36f, 0.36f, 0, ""),
        new Control("a", BUTTON, 1, -0.36f, 0.77f, 0.19f, 0.19f, A, "A"),
        new Control("b", BUTTON, 1, -0.19f, 0.60f, 0.19f, 0.19f, B, "B"),
        new Control("x", BUTTON, 1, -0.53f, 0.60f, 0.19f, 0.19f, X, "X"),
        new Control("y", BUTTON, 1, -0.36f, 0.43f, 0.19f, 0.19f, Y, "Y"),
        new Control("lt", TRIGGER, 0, 0.17f, 0.17f, 0.28f, 0.13f, L2, "LT"),
        new Control("lb", BUTTON, 0, 0.50f, 0.17f, 0.30f, 0.13f, LB, "LB"),
        new Control("rt", TRIGGER, 1, -0.17f, 0.17f, 0.28f, 0.13f, R2, "RT"),
        new Control("rb", BUTTON, 1, -0.50f, 0.17f, 0.30f, 0.13f, RB, "RB"),
        new Control("back", BUTTON, 0.5f, -0.22f, 0.22f, 0.11f, 0.11f, BACK, "⧉"),
        new Control("start", BUTTON, 0.5f, 0.22f, 0.22f, 0.11f, 0.11f, START, "≡"),
        new Control("home", BUTTON, 0.5f, 0f, 0.42f, 0.12f, 0.12f, HOME, "⌂"),
        new Control("l3", BUTTON, 0, 0.68f, 0.45f, 0.12f, 0.12f, L3, "L3"),
        new Control("r3", BUTTON, 1, -0.72f, 0.50f, 0.12f, 0.12f, R3, "R3"),
        new Control("extra1", BUTTON, 0.5f, -0.21f, 0.58f, 0.13f, 0.13f, 0, "1"),
        new Control("extra2", BUTTON, 0.5f, 0.21f, 0.58f, 0.13f, 0.13f, 0, "2"),
        new Control("extra3", BUTTON, 0.5f, 0f, 0.61f, 0.13f, 0.13f, 0, "3"),
        new Control("extra4", BUTTON, 0.5f, 0f, 0.80f, 0.13f, 0.13f, 0, "4"),
        new Control("menu", MENU, 0.5f, 0f, 0.06f, 0.16f, 0.09f, 0, "⋯"),
    };
    static final int N = CONTROLS.length;
    // Alternate anchored centres keep all six buttons together on narrow and wide displays.
    private static final float[] FIGHT_X=new float[N], FIGHT_Y=new float[N];
    static {
        String[] rows={"x","y","extra1","a","b","extra2"};
        for (int i=0;i<rows.length;i++) {
            int key=index(rows[i]);
            FIGHT_X[key]=.63f-.23f*(i%3);
            FIGHT_Y[key]=i<3 ? -.115f : .115f;
        }
        FIGHT_X[index("r3")]=.72f;
        FIGHT_Y[index("r3")]=-.33f;
    }

    static int index(String id) {
        for (int i = 0; i < N; i++) if (CONTROLS[i].id.equals(id)) return i;
        return -1;
    }

    /** A face button stays at least this wide, on any screen. */
    static final float MIN_MM = 10f;
    static final float SCALE_MIN = 0.5f, SCALE_MAX = 2f, OPACITY_MIN = 0.2f, OPACITY_MAX = 0.8f;
    /** A small button still takes touches this far from its centre, in screen heights. */
    static final float REACH_MIN = 0.045f;
    /** Dragged controls land on multiples of this, in screen heights. */
    static final float GRID = 0.02f;
    static final float DEAD_ZONE = 0.10f;
    /** No direction this near the d-pad's centre, of its half size. */
    static final float DPAD_CENTRE = 0.25f;

    static final String STANDARD = "standard", SIMPLE = "simple", KEYBOARD = "keyboard";
    static final String NINTENDO="switch", FIGHT="fight";
    private static final int VERSION = 3;

    String id, name, template;
    int style, curve;
    boolean swapAB, swapXY, dualKeys, fighting, showTrail;
    final boolean[] moved = new boolean[N], hidden = new boolean[N];
    final float[] fx = new float[N], fy = new float[N], scale = new float[N];
    final GamepadBinding[] bindings = new GamepadBinding[N];
    float deadZone, sensitivity;
    float opacity = 0.5f;
    boolean floatingSticks = true;

    GamepadLayout(String id, String name) {
        this.id = id;
        this.name = name;
        template=builtIn(id) ? id : STANDARD;
        reset();
    }

    /** Every control where the layout puts it, as it came. */
    void reset() {
        for (int i = 0; i < N; i++) {
            moved[i] = false;
            hidden[i] = CONTROLS[i].extra();
            bindings[i] = hidden[i] ? GamepadBinding.chord(CONTROLS[i].label) : GamepadBinding.ORIGINAL;
            scale[i] = 1f;
        }
        style=NINTENDO.equals(template) ? SWITCH : XBOX;
        curve=0;
        swapAB=swapXY=false;
        dualKeys=!KEYBOARD.equals(template);
        fighting=FIGHT.equals(template);
        showTrail=false;
        if (fighting) {
            for (String gone:new String[]{"stick_r","rt","rb"}) hidden[index(gone)]=true;
            int rb=index("extra1"), rt=index("extra2");
            hidden[rb]=hidden[rt]=false;
            bindings[rb]=GamepadBinding.pad(1 << (RB-1));
            bindings[rt]=GamepadBinding.pad(1 << (R2-1));
            scale[rb]=scale[rt]=.19f/.13f;
            scale[index("dpad")]=.44f/.32f;
            scale[index("stick_l")]=.32f/.44f;
        }
        if (SIMPLE.equals(template)) {
            for (String gone : new String[]{"stick_r", "lt", "rt", "back", "home", "l3", "r3"}) hidden[index(gone)] = true;
        }
        if (KEYBOARD.equals(template)) {
            bindings[index("stick_l")] = GamepadBinding.WASD;
            bindings[index("stick_r")] = GamepadBinding.MOUSE;
            bindings[index("dpad")] = GamepadBinding.ARROWS;
            String[] ids = {"a","b","x","y","lt","lb","rt","rb","back","start","home","l3","r3"};
            String[] keys = {"Space","Ctrl","E","R","M3","Shift","M1","Tab","Esc","Enter","M","Q","F"};
            for (int i=0;i<ids.length;i++) bindings[index(ids[i])] = GamepadBinding.chord(keys[i]);
            for (String gone : new String[]{"dpad","home","l3","r3"}) hidden[index(gone)]=true;
        }
        deadZone=DEAD_ZONE;
        sensitivity=1f;
        opacity = 0.5f;
        floatingSticks = true;
    }

    static boolean builtIn(String id) {
        return STANDARD.equals(id) || SIMPLE.equals(id) || KEYBOARD.equals(id) || NINTENDO.equals(id) || FIGHT.equals(id);
    }

    static String recommended(String key, boolean custom) {
        if (custom) return KEYBOARD;
        if (key==null) return STANDARD;
        int at=key.indexOf('@');
        String app=at<0 ? key : key.substring(0,at);
        return app.equals("pad/dev.eden.eden_emulator") || app.equals("pad/org.nx2a.sifu.test")
                || app.equals("pad/org.nx2a.sifu") ? NINTENDO : STANDARD;
    }

    void resetControl(int i, GamepadLayout defaults) {
        moved[i]=false;
        scale[i]=defaults.scale[i];
        hidden[i]=false;
        bindings[i]=defaults.bindings[i];
    }

    private boolean usesBinding(int kind) {
        for (int i=0;i<N;i++)
            if (!hidden[i] && CONTROLS[i].kind!=MENU && bindings[i].kind==kind) return true;
        return false;
    }

    boolean usesHid() { return usesBinding(GamepadBinding.HID); }

    boolean needsAndroid() { return usesHid() || usesBinding(GamepadBinding.TOUCH); }

    GamepadLayout copy(String newId, String newName) {
        GamepadLayout c = new GamepadLayout(newId, newName);
        c.set(this);
        return c;
    }

    /** Takes everything but the id and name from another (the editor's Cancel). */
    void set(GamepadLayout from) {
        System.arraycopy(from.moved, 0, moved, 0, N);
        System.arraycopy(from.hidden, 0, hidden, 0, N);
        System.arraycopy(from.fx, 0, fx, 0, N);
        System.arraycopy(from.fy, 0, fy, 0, N);
        System.arraycopy(from.scale, 0, scale, 0, N);
        System.arraycopy(from.bindings, 0, bindings, 0, N);
        deadZone=from.deadZone;
        sensitivity=from.sensitivity;
        opacity = from.opacity;
        floatingSticks = from.floatingSticks;
        template=from.template;
        style=from.style;
        curve=from.curve;
        swapAB=from.swapAB;
        swapXY=from.swapXY;
        dualKeys=from.dualKeys;
        fighting=from.fighting;
        showTrail=from.showTrail;
    }

    // ---- where things are, in pixels of a W x H screen ----

    /** Keep both thumb clusters apart even on portrait and 4:3 displays. */
    static float unit(float W,float H) { return Math.min(H,W/2.1f); }

    static float sizeFactor(float H, float ydpi) {
        if (H <= 0 || ydpi <= 0) return 1f;
        float faceMm = CONTROLS[index("a")].w * H / ydpi * 25.4f;
        return faceMm >= MIN_MM ? 1f : MIN_MM / faceMm;
    }

    /** Control i's centre x, y and half its width and height. */
    void box(int i, float W, float H, float factor, float[] b) {
        Control c = CONTROLS[i];
        float unit=unit(W,H);
        if (moved[i]) {
            b[0] = fx[i] * W;
            b[1] = fy[i] * H;
        } else if (FIGHT.equals(template) && FIGHT_X[i]!=0) {
            b[0]=W-FIGHT_X[i]*unit;
            b[1]=.635f*H+FIGHT_Y[i]*unit;
        } else {
            Control position=c;
            if (FIGHT.equals(template) && (c.kind==STICK_L || c.kind==DPAD))
                position=CONTROLS[index(c.kind==STICK_L ? "dpad" : "stick_l")];
            b[0] = position.anchor * W + position.x * unit;
            b[1] = position.y * H;
        }
        // Preserve saved coordinates, but leave room for the outline and gesture edges.
        float inset=unit*.025f;
        float size=unit*factor*scale[i]/2;
        if (c.kind==MENU) size=Math.max(size,unit*.68f);
        if (!moved[i] && scale[i]==1f && c.anchor!=.5f && c.w>c.h) size=Math.min(size,unit*.535f);
        b[2]=Math.min(c.w*size,W/2-inset);
        b[3]=Math.min(c.h*size,H/2-inset);
        b[0]=clamp(b[0],b[2]+inset,W-b[2]-inset);
        b[1]=clamp(b[1],b[3]+inset,H-b[3]-inset);
    }

    static float corner(int i, float[] b) {
        float m = Math.min(b[2], b[3]);
        return CONTROLS[i].round() || CONTROLS[i].kind == DPAD ? m : m * 0.7f;
    }

    /** Signed distance from (px, py) to control i's edge, negative inside. */
    static float sdf(int i, float[] b, float px, float py) {
        float rad = corner(i, b);
        float qx = Math.abs(px - b[0]) - b[2] + rad, qy = Math.abs(py - b[1]) - b[3] + rad;
        float ox = Math.max(qx, 0), oy = Math.max(qy, 0);
        return (float) Math.sqrt(ox * ox + oy * oy) + Math.min(Math.max(qx, qy), 0) - rad;
    }

    /** Keep edges forgiving while leaving the gaps usable by the underlying desktop. */
    static float reach(int i, float[] b, float H, float factor) {
        float m = Math.min(b[2], b[3]);
        int k = CONTROLS[i].kind;
        if (k == MENU) return 0;
        if (k == BUTTON || k == TRIGGER) return Math.max(m * 0.22f, REACH_MIN * H * factor - m);
        return m * 0.18f;
    }

    /**
     * The control a touch at (px, py) is for: the one it is deepest in, or else the nearest within reach. -1 for none.
     * editing: hidden ones too (they are shown faintly, to bring them back).
     */
    int hit(float px, float py, float W, float H, float factor, boolean editing, float[] tmp) {
        int best = -1;
        float bestScore = Float.MAX_VALUE;
        for (int i = 0; i < N; i++) {
            if (hidden[i] && (!editing || CONTROLS[i].extra())) continue;
            box(i, W, H, factor, tmp);
            float d = sdf(i, tmp, px, py);
            if (!editing && CONTROLS[i].kind==MENU && d<=0) return i;
            if (d > reach(i, tmp, unit(W,H), factor)) continue;
            // Inside beats near; among those inside, the smaller control (a button over a stick's edge)
            float score = d < 0 ? -1e6f + Math.min(tmp[2], tmp[3]) : d;
            if (hidden[i]) score+=1e4f;
            if (score < bestScore) {
                bestScore = score;
                best = i;
            }
        }
        return best;
    }

    /** A dragged centre on one axis: kept on the screen, on the grid when it fits. */
    static float dragPos(float p, float half, float extent, float step) {
        float lo = Math.min(half, extent / 2), hi = extent - lo;
        if (step > 0) {
            float first = (float) Math.ceil(lo / step), last = (float) Math.floor(hi / step);
            if (first <= last) return Math.min(Math.max(Math.round(p / step), first), last) * step;
        }
        return Math.min(Math.max(p, lo), hi);
    }

    /** Moves control i's centre to (px, py) pixels, on the grid. */
    void moveTo(int i, float px, float py, float W, float H, float factor) {
        Control c=CONTROLS[i];
        float u=unit(W,H);
        moved[i] = true;
        fx[i] = dragPos(px, c.w*u*factor*scale[i]/2, W, GRID*u) / W;
        fy[i] = dragPos(py, c.h*u*factor*scale[i]/2, H, GRID*u) / H;
    }

    // ---- input ----

    void swapLeft(float width, float height, float factor) {
        if (width<=0 || height<=0) return;
        int left=index("stick_l"), dpad=index("dpad");
        float[] a=new float[4], b=new float[4];
        box(left,width,height,factor,a);
        box(dpad,width,height,factor,b);
        moved[left]=moved[dpad]=true;
        fx[left]=b[0]/width;
        fy[left]=b[1]/height;
        fx[dpad]=a[0]/width;
        fy[dpad]=a[1]/height;
        float ratio=CONTROLS[left].w/CONTROLS[dpad].w;
        float old=scale[left];
        scale[left]=clamp(scale[dpad]/ratio,SCALE_MIN,SCALE_MAX);
        scale[dpad]=clamp(old*ratio,SCALE_MIN,SCALE_MAX);
    }

    private static int opposite(int button, boolean ab, boolean xy) {
        if (ab && (button==A || button==B)) return A+B-button;
        if (xy && (button==X || button==Y)) return X+Y-button;
        return button;
    }

    /** Stock buttons follow the two swap flags. Explicit bindings are already report bits. */
    int buttonMask(int i) {
        GamepadBinding binding=bindings[i];
        if (binding!=GamepadBinding.ORIGINAL) return binding.mask;
        int button=opposite(CONTROLS[i].button,swapAB,swapXY);
        return button==0 ? 0 : 1 << (button-1);
    }

    int faceButton(int i) {
        int mask=buttonMask(i);
        if (Integer.bitCount(mask)!=1) return 0;
        int button=opposite(Integer.numberOfTrailingZeros(mask)+1,swapAB,swapXY);
        return button==A || button==B || button==X || button==Y
                ? opposite(button,style==SWITCH,style==SWITCH) : 0;
    }

    static String buttonNames(int mask) { return names(mask,XBOX,false,false); }
    String capNames(int mask) { return names(mask,style,swapAB,swapXY); }

    private static String names(int mask, int style, boolean ab, boolean xy) {
        StringBuilder text=new StringBuilder();
        for (int button:PAD_BUTTONS) {
            if ((mask & (1 << (button-1)))==0) continue;
            if (text.length()!=0) text.append('+');
            text.append(CAPS[style][opposite(button,ab,xy)]);
        }
        return text.toString();
    }

    String caption(int i) {
        if (bindings[i]==GamepadBinding.ORIGINAL) {
            int button=CONTROLS[i].button;
            return button==0 ? CONTROLS[i].label : CAPS[style][button];
        }
        return bindings[i].kind==GamepadBinding.HID ? capNames(bindings[i].mask) : bindings[i].label;
    }

    /** The hat (GAMEPAD.md §4: 0 up, clockwise, 8 none) for an offset from the d-pad's centre; half: its half size. */
    static int hat(float dx, float dy, float half) {
        if (Math.hypot(dx, dy) < half * DPAD_CENTRE) return GamepadHid.HAT_NONE;
        double a = Math.toDegrees(Math.atan2(dx, -dy));   // 0 up, 90 right
        if (a < 0) a += 360;
        return (int) Math.floor((a + 22.5) / 45) % 8;
    }

    /** Tapping pulls fully. Sliding down over two button heights progressively releases. */
    static int trigger(float travel,float halfHeight) {
        return Math.round(255*clamp(1f-travel/(4*halfHeight),0,1));
    }

    /** A stick's offset (in its radii) as the two axis values, -32767..32767: round, with a dead zone. */
    void stick(float ux, float uy, int[] out) {
        float len = (float) Math.hypot(ux, uy);
        if (len <= deadZone) {
            out[0] = out[1] = 0;
            return;
        }
        float m = Math.min(1f, (len - deadZone) * sensitivity / (1f - deadZone));
        if (curve==1) m*=m;
        else if (curve==2) m*=2f-m;
        m/=len;
        out[0] = Math.round(ux * m * 32767);
        out[1] = Math.round(uy * m * 32767);
    }

    // ---- saved as JSON ----

    JSONObject toJson() throws JSONException {
        JSONObject o = new JSONObject();
        o.put("v", VERSION);
        o.put("id", id);
        o.put("name", name);
        o.put("template",template);
        o.put("style",style);
        o.put("swapAB",swapAB);
        o.put("swapXY",swapXY);
        o.put("dualKeys",dualKeys);
        o.put("fighting",fighting);
        o.put("showTrail",showTrail);
        o.put("curve",curve);
        o.put("opacity", opacity);
        o.put("deadZone", deadZone);
        o.put("sensitivity", sensitivity);
        o.put("floating", floatingSticks);
        JSONObject cs = new JSONObject();
        for (int i = 0; i < N; i++) {
            if (!moved[i] && !hidden[i] && scale[i] == 1f && bindings[i]==GamepadBinding.ORIGINAL) continue;
            JSONObject c = new JSONObject();
            if (moved[i]) {
                c.put("x", fx[i]);
                c.put("y", fy[i]);
            }
            if (bindings[i]!=GamepadBinding.ORIGINAL) c.put("binding",bindings[i].serialize());
            if (scale[i] != 1f) c.put("s", scale[i]);
            if (hidden[i]) c.put("hidden", true);
            cs.put(CONTROLS[i].id, c);
        }
        o.put("controls", cs);
        return o;
    }

    /** Throws for what is not a layout of this version. Controls it does not know are left out, missing ones stay as they come. */
    static GamepadLayout fromJson(JSONObject o) throws JSONException {
        int version=o.getInt("v");
        if (version<1 || version>VERSION) throw new JSONException("version " + version);
        GamepadLayout l = new GamepadLayout(o.getString("id"), o.getString("name"));
        String template=o.optString("template",l.template);
        if (!builtIn(l.id) && builtIn(template)) l.template=template;
        l.style=(int)clamp((float)o.optDouble("style",l.style),XBOX,PS);
        l.curve=(int)clamp((float)o.optDouble("curve",0),0,2);
        l.swapAB=o.optBoolean("swapAB",false);
        l.swapXY=o.optBoolean("swapXY",false);
        l.dualKeys=o.optBoolean("dualKeys",l.dualKeys);
        l.fighting=o.optBoolean("fighting",l.fighting);
        l.showTrail=o.optBoolean("showTrail",false);
        // Saved controls replace the built-in hidden set entirely
        for (int i = 0; i < N; i++) {
            l.hidden[i] = CONTROLS[i].extra();
            l.scale[i]=1;
            if (!CONTROLS[i].extra()) l.bindings[i]=GamepadBinding.ORIGINAL;
        }
        l.deadZone=clamp((float)o.optDouble("deadZone", DEAD_ZONE),0f,0.4f);
        l.sensitivity=clamp((float)o.optDouble("sensitivity", 1f),0.5f,3f);
        l.opacity = clamp((float) o.optDouble("opacity", 0.5), OPACITY_MIN, OPACITY_MAX);
        l.floatingSticks = o.optBoolean("floating", true);
        JSONObject cs = o.optJSONObject("controls");
        if (cs != null) {
            for (int i = 0; i < N; i++) {
                JSONObject c = cs.optJSONObject(CONTROLS[i].id);
                if (c == null) continue;
                if (c.has("x") && c.has("y")) {
                    l.moved[i] = true;
                    l.fx[i] = clamp((float) c.getDouble("x"), 0, 1);
                    l.fy[i] = clamp((float) c.getDouble("y"), 0, 1);
                }
                if (c.has("binding") && CONTROLS[i].kind!=MENU) {
                    try {
                        GamepadBinding binding=GamepadBinding.parse(c.getString("binding"));
                        if (binding==GamepadBinding.ORIGINAL && CONTROLS[i].extra()
                                || binding.mask!=0 && CONTROLS[i].directional()
                                || binding.kind==GamepadBinding.CHORD && CONTROLS[i].directional()
                                || (binding.kind==GamepadBinding.DIRECTIONS || binding.kind==GamepadBinding.LOOK)
                                && !CONTROLS[i].directional()) throw new IllegalArgumentException();
                        l.bindings[i]=binding;
                    } catch (IllegalArgumentException ex) { throw new JSONException("Invalid binding"); }
                }
                l.scale[i] = clamp((float) c.optDouble("s", 1), SCALE_MIN, SCALE_MAX);
                l.hidden[i] = c.optBoolean("hidden", false) && CONTROLS[i].kind != MENU;
            }
        }
        return l;
    }

    static JSONArray toJson(java.util.List<GamepadLayout> all) throws JSONException {
        JSONArray a = new JSONArray();
        for (GamepadLayout l : all) a.put(l.toJson());
        return a;
    }

    static float clamp(float v, float lo, float hi) {
        return !(v >= lo) ? lo : Math.min(v, hi);
    }
}
