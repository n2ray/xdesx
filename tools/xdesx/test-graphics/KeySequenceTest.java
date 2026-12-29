package com.termux.x11;
import java.nio.file.Files;
import java.util.HashMap;
public final class KeySequenceTest {
    public static void main(String[] args) throws Exception {
        assert !DesktopExperiment.graphicsDefault(DesktopExperiment.RESPONSE);
        for (String key:new String[]{DesktopExperiment.FAST,DesktopExperiment.COPY,
                DesktopExperiment.IDLE,DesktopExperiment.SPARSE,DesktopExperiment.CACHE})
            assert DesktopExperiment.graphicsDefault(key);
        KeySequence k=new KeySequence();
        Object a=new Object(),b=new Object();
        assert !k.press(a,57,true,1);
        assert !k.press(a,57,true,90000000);
        assert !k.press(a,57,false,95000000);
        assert k.press(a,57,true,160000000);
        assert !k.press(b,48,true,170000000);
        assert !k.press(b,57,true,500000000);
        assert !k.press(b,800,true,510000000);
        assert !k.press(a,57,true,530000000);
        k.reset();
        assert !k.press(a,57,true,540000000);
        var dir=Files.createTempDirectory(java.nio.file.Path.of("."),"xd");
        for (int mask=0;mask<16;mask++) {
            var env=new HashMap<String,String>();
            DesktopExperiment.begin(dir.toFile(),env,(mask&1)!=0,(mask&2)!=0,(mask&4)!=0,(mask&8)!=0);
            String mode=(mask&3)!=3?"off":(mask&4)==0?"copy":(mask&8)==0?"idle":"sparse";
            assert mode.equals(env.get("XDESX_GLAMOR_SYNC"));
        }
        Files.delete(dir);
        System.out.println("PASS distinct presses, viewer reset, repeat, invalid scan and 16 graphics settings");
    }
}
