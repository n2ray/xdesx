package com.termux.x11;

import org.json.JSONObject;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Paths;

public final class GamepadCheck {
    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    private static void report(ByteBuffer b, int buttons, int hat, int... axes) {
        check(b.getInt() == 12 && b.getShort() == 13, "UHID_INPUT2 size");
        check(b.getShort() == buttons && b.get() == hat, "buttons and hat");
        for (int i = 0; i < 6; i++)
            check((i < 4 ? b.getShort() : b.get() & 255) == axes[i], "axis " + i);
    }

    private static void neutral(ByteBuffer b) {
        report(b, 0, 8, 0, 0, 0, 0, 0, 0);
    }

    private static void mapping() {
        GamepadLayout keyboard=new GamepadLayout(GamepadLayout.KEYBOARD,"keyboard");
        check(!keyboard.usesHid() && !keyboard.needsAndroid(),"keyboard template usable on Linux");
        GamepadLayout touch=new GamepadLayout(GamepadLayout.STANDARD,"touch");
        check(touch.usesHid(),"standard template requests a gamepad");
        GamepadBinding tap=new GamepadBinding(.4f,.3f,0,2);
        for (int i=0;i<GamepadLayout.N;i++)
            if (GamepadLayout.CONTROLS[i].kind!=GamepadLayout.MENU) touch.bindings[i]=tap;
        check(touch.needsAndroid() && !touch.usesHid(),"touch-only template ignores menu");
        int a=GamepadLayout.index("a");
        touch.bindings[a]=GamepadBinding.ORIGINAL;
        check(touch.usesHid(),"mixed touch and native buttons");
        touch.hidden[a]=true;
        check(!touch.usesHid(),"hidden native button does not create a gamepad");
        check(GamepadLayout.trigger(0,20)==255 && GamepadLayout.trigger(40,20)==128
                && GamepadLayout.trigger(85,20)==0,"analog trigger travel");
        check(keyboard.bindings[GamepadLayout.index("stick_l")]==GamepadBinding.WASD,"WASD preset");
        check(keyboard.bindings[GamepadLayout.index("rt")].scans[0]==-1,"left mouse preset");
        GamepadLayout copy=keyboard.copy("copy","copy");
        keyboard.reset();
        GamepadBinding chord=GamepadBinding.chord("Ctrl+Shift+F12");
        copy.bindings[3]=chord;
        check(keyboard.bindings[3].scans[0]==57,"independent copy");
        check(java.util.Arrays.equals(chord.scans,new int[]{29,42,88}),"Linux scans");
        check(GamepadBinding.parse(chord.serialize()).label.equals(chord.label),"chord saved");
        check(GamepadBinding.chord("Alt").scans[0]==56 && GamepadBinding.chord("Z").scans[0]==44,"key table");
        GamepadBinding target=new GamepadBinding(.2f,.7f,.1f,2);
        check(GamepadBinding.parse(target.serialize()).matches(2.01f) && !target.matches(1.7f),"recalibration");
        for (String invalid:new String[]{"@NaN,0,0,2","@1,2,1,1","Ctrl+Unknown","F1+F2",
                "#0","#-1","#4","#32","#32768","#91","#notANumber"}) {
            try { GamepadBinding.parse(invalid); throw new AssertionError(invalid); }
            catch (IllegalArgumentException expected) { }
        }
        StringBuilder log=new StringBuilder();
        GamepadOutput output=new GamepadOutput(new GamepadOutput.Sink(){
            public void key(int scan,boolean down){ log.append(down?"+":"-").append(scan); }
            public void button(int b,boolean down){ log.append(down?"+M":"-M").append(b); }
            public void move(int x,int y){ log.append("d").append(x).append(",").append(y); }
            public void touches(int action,int[] ids,float[] x,float[] y) {
                log.append(action).append(java.util.Arrays.toString(ids));
                if (ids.length==2) check(Math.abs(x[1]-.25f)<.001f && Math.abs(y[1]-.6f)<.001f,"drag target");
            }
        });
        output.press(29);
        output.press(46);
        output.press(29);
        output.press(-3);
        output.flush();
        output.press(29);
        output.press(-3);
        output.flush();
        output.release();
        check(log.toString().equals("+29+46+M3-46-M3-29"),"shared modifier and cancellation "+log);
        log.setLength(0);
        output.direction(GamepadBinding.WASD,1);
        output.flush();
        output.direction(GamepadBinding.WASD,2);
        output.flush();
        output.flush();
        output.look(.3f,-.3f);
        output.look(.3f,-.3f);
        check(log.toString().equals("+17+32-17-32d1,-1"),"diagonal and fractional mouse "+log);
        log.setLength(0);
        output.touch(3,target,0,0);
        output.touch(0,target,1,-1);
        output.flush();
        output.touch(0,target,1,-1);
        output.flush();
        output.release();
        check(log.toString().equals("0[3]261[3, 0]6[3, 0]3[0]"),"pointer order and cancel "+log);
        log.setLength(0);
        output.touch(1,target,0,0);
        output.flush();
        output.touch(1,target,0,0);
        output.flush();
        output.touch(1,target,1,1);
        output.flush();
        output.flush();
        check(log.toString().equals("0[1]2[1]1[1]"),"skip stationary frames, drag, final lift "+log);
    }

    private static void migration() throws Exception {
        // Version 1 was exported from the XDesk clipboard without a bindings field.
        JSONObject old=new JSONObject().put("v",1).put("id","simple").put("name","legacy")
                .put("controls",new JSONObject().put("x",new JSONObject().put("hidden",true))
                .put("a",new JSONObject().put("x",.45f).put("y",.33f).put("s",1.3f)));
        GamepadLayout migrated=GamepadLayout.fromJson(new JSONObject(old.toString()));
        int a=GamepadLayout.index("a");
        check(migrated.moved[a] && migrated.fx[a]==.45f && migrated.scale[a]==1.3f,"legacy geometry");
        check(migrated.hidden[GamepadLayout.index("x")] && migrated.hidden[GamepadLayout.index("extra1")]
                && !migrated.hidden[GamepadLayout.index("lt")],"legacy visibility");
        GamepadLayout keyboard=new GamepadLayout(GamepadLayout.KEYBOARD,"keys");
        keyboard.bindings[a]=GamepadBinding.ORIGINAL;
        keyboard.deadZone=.2f;
        keyboard.sensitivity=1.5f;
        keyboard.bindings[0]=new GamepadBinding(.2f,.8f,.12f,1.8f);
        keyboard.bindings[GamepadLayout.index("extra1")]=GamepadBinding.chord("Ctrl+Alt+F12");
        keyboard.hidden[GamepadLayout.index("extra1")]=false;
        String json=keyboard.toJson().toString();
        GamepadLayout restored=GamepadLayout.fromJson(new JSONObject(json));
        check(restored.toJson().toString().equals(json),"round-trip layout");
        check(restored.bindings[a]==GamepadBinding.ORIGINAL && restored.needsAndroid(),"explicit original binding");
        check(restored.bindings[0].matches(1.8f) && !restored.bindings[0].matches(1f),"touch target saved");
        check(restored.deadZone==.2f && restored.sensitivity==1.5f,"stick tuning");
        restored.set(migrated);
        check(restored.bindings[0]==GamepadBinding.ORIGINAL && restored.fx[a]==.45f,"cancel edits");
    }

    private static void profiles() throws Exception {
        int a=GamepadLayout.index("a"), b=GamepadLayout.index("b"), x=GamepadLayout.index("x");
        int extra=GamepadLayout.index("extra1"), stick=GamepadLayout.index("stick_l"), dpad=GamepadLayout.index("dpad");
        GamepadLayout stock=new GamepadLayout(GamepadLayout.NINTENDO,"Switch");
        check(GamepadLayout.recommended("pad/dev.eden.eden_emulator@10",false).equals(stock.id)
                && GamepadLayout.recommended("pad/org.nx2a.sifu.test",false).equals(stock.id)
                && GamepadLayout.recommended("pad/org.nx2a.sifu.testing",false).equals(GamepadLayout.STANDARD)
                && GamepadLayout.recommended("custom/dev.eden.eden_emulator",true).equals(GamepadLayout.KEYBOARD),
                "recommendations respect package, Android profile and input mode");
        check(stock.caption(b).equals("A") && stock.buttonMask(b)==2 && stock.faceButton(b)==GamepadLayout.A
                && stock.caption(x).equals("Y") && stock.buttonMask(x)==8,"Switch by position");
        GamepadLayout l=stock.copy("mine","mine");
        l.swapAB=true;
        check(l.buttonMask(a)==2 && l.caption(a).equals("B") && l.buttonMask(x)==8,"independent AB swap");
        l.swapXY=true;
        check(l.buttonMask(x)==16 && l.capNames(1).equals("A") && stock.buttonMask(a)==1,"Switch by letter and copy");
        l.style=GamepadLayout.PS;
        l.swapAB=l.swapXY=false;
        check(l.caption(a).equals("×") && l.caption(x).equals("□") && l.caption(GamepadLayout.index("lt")).equals("L2"),
                "PlayStation legends");
        l.bindings[extra]=GamepadBinding.pad(192);
        l.hidden[extra]=false;
        l.bindings[a]=GamepadBinding.pad(3);
        l.dualKeys=false;
        l.fighting=true;
        l.showTrail=true;
        l.curve=1;
        l.swapLeft(2160,1080,1);
        GamepadLayout out=GamepadLayout.fromJson(new JSONObject(l.toJson().toString()));
        check(out.buttonMask(extra)==192 && out.caption(extra).equals("L1+R1")
                && GamepadLayout.buttonNames(out.buttonMask(extra)).equals("LB+RB") && out.buttonMask(a)==3,
                "chords and extra native keys round-trip");
        check(!out.dualKeys && out.fighting && out.showTrail && out.curve==1 && out.template.equals(stock.id)
                && out.fx[dpad]<out.fx[stick] && out.scale[dpad]>1,"swap, profile and tuning saved");
        int[] axes=new int[2];
        int last=0;
        for (int curve:new int[]{1,0,2}) {
            out.curve=curve;
            out.stick(.55f,0,axes);
            check(axes[0]>last && axes[1]==0,"increasing response");
            last=axes[0];
            out.stick(2,0,axes);
            check(axes[0]==32767,"outside stick stays saturated");
        }
        JSONObject invalid=l.toJson();
        invalid.getJSONObject("controls").getJSONObject("dpad").put("binding","#3");
        try { GamepadLayout.fromJson(invalid); throw new AssertionError("button on D-pad"); }
        catch (org.json.JSONException expected) { }
        GamepadLayout fight=new GamepadLayout(GamepadLayout.FIGHT,"fight").copy("copy","copy");
        out=GamepadLayout.fromJson(new JSONObject(fight.toJson().toString()));
        check(out.fighting && out.caption(extra).equals("RB") && !out.hidden[extra] && out.scale[extra]>1,
                "six-key preset copy");
        float[] box=new float[4], tmp=new float[4];
        for (int w:new int[]{720,1920,2400}) for (int i=0;i<GamepadLayout.N;i++) {
            if (out.hidden[i]) continue;
            out.box(i,w,1080,1.13f,box);
            check(out.hit(box[0],box[1],w,1080,1.13f,false,tmp)==i,"fight control "+i);
        }
        out.reset();
        check(out.template.equals(GamepadLayout.FIGHT) && out.buttonMask(extra)==128,"reset to source preset");
        GamepadLayout v2=GamepadLayout.fromJson(new JSONObject().put("v",2).put("id","old").put("name","old"));
        check(v2.style==GamepadLayout.XBOX && v2.buttonMask(b)==2 && v2.curve==0,"legacy Xbox output");
    }

    private static void edges() {
        GamepadLayout layout=new GamepadLayout(GamepadLayout.STANDARD,"test");
        float[] b=new float[4], tmp=new float[4];
        int menu=GamepadLayout.index("menu"), stick=GamepadLayout.index("stick_l");
        for (int[] viewport:new int[][]{{383,425},{854,383},{720,1440},{1920,1080}}) {
            int w=viewport[0],h=viewport[1];
            layout.reset();
            for (int i=0;i<GamepadLayout.N;i++) {
                if (layout.hidden[i]) continue;
                layout.box(i,w,h,1.13f,b);
                check(layout.hit(b[0],b[1],w,h,1.13f,false,tmp)==i,"control center "+i);
                check(b[0]>b[2] && b[1]>b[3] && b[0]+b[2]<w && b[1]+b[3]<h,"safe inset "+i);
            }
            layout.box(menu,w,h,1.13f,b);
            check(layout.hit(b[0],b[1]+b[3]+1,w,h,1.13f,false,tmp)!=menu,"avoid accidental menu");
            layout.box(stick,w,h,1.13f,b);
            check(layout.hit(b[0]+b[2]*1.3f,b[1],w,h,1.13f,false,tmp)!=stick,"stick outside pass through");
            layout.scale[stick]=GamepadLayout.SCALE_MAX;
            layout.moveTo(stick,w,h,w,h,1.13f);
            layout.box(stick,w,h,1.13f,b);
            check(b[0]+b[2]<w && b[1]+b[3]<h,"max-size stick outline");
        }
    }

    public static void main(String[] args) throws Exception {
        edges();
        migration();
        mapping();
        profiles();
        GamepadLayout layout = new GamepadLayout(GamepadLayout.STANDARD, "test");
        float[] box = new float[4];
        for (int width:new int[]{3200,2560,1920,720}) {
            for (int i=0;i<GamepadLayout.N;i++) {
                if (layout.hidden[i]) continue;
                layout.box(i,width,1440,1,box);
                check(layout.hit(box[0],box[1],width,1440,1,false,new float[4])==i,
                        width+" "+GamepadLayout.CONTROLS[i].id);
            }
        }
        check(GamepadLayout.hat(0, 0, 100) == 8 && GamepadLayout.hat(80, -80, 100) == 1, "D-pad");
        int[] axes = new int[2];
        layout.stick(0.05f, 0, axes);
        check(axes[0] == 0 && axes[1] == 0, "dead zone");
        layout.stick(1, -1, axes);
        check(Math.abs(Math.hypot(axes[0], axes[1]) - 32767) < 1, "diagonal");
        GamepadHid pad = new GamepadHid(args[0]);
        pad.open();
        pad.state(1 << (GamepadLayout.A - 1) | 1 << (GamepadLayout.R2 - 1),
                1, axes[0], axes[1], -40000, 40000, -1, 300);
        pad.end();
        pad.open();
        pad.state(1 << (GamepadLayout.R3 - 1), 8, 1, 2, 3, 4, 5, 6);
        pad.close();
        ByteBuffer b = ByteBuffer.wrap(Files.readAllBytes(Paths.get(args[0]))).order(ByteOrder.LITTLE_ENDIAN);
        check(b.getInt() == 11, "UHID_CREATE2");
        check(b.getInt(264) == 0x045e && b.getInt(268) == 0x028e, "Xbox identity");
        b.position(4380);
        neutral(b);
        report(b, 513, 1, axes[0], axes[1], -32768, 32767, 0, 255);
        neutral(b);
        neutral(b);
        report(b, 16384, 8, 1, 2, 3, 4, 5, 6);
        neutral(b);
        check(b.getInt() == 1 && b.remaining() == 4376, "single UHID_DESTROY");
        System.out.println("GamepadCheck ok");
    }
}
