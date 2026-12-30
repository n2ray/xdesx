// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Random;

public final class MacFifthRoundCheck {
    private static void check(boolean ok) { if (!ok) throw new AssertionError(); }
    private static ByteBuffer tone(int n,double hz) {
        ByteBuffer b=ByteBuffer.allocateDirect(1920).order(ByteOrder.LITTLE_ENDIAN);
        for (int i=0;i<480;i++) {
            short v=(short)(30000*Math.sin((n*480+i)*hz*Math.PI/24000));
            b.putShort(v).putShort((short)-v);
        }
        b.flip();
        return b;
    }
    public static void main(String[] args) {
        for (int hz:new int[]{220,440,800}) {
            MacTempo t=new MacTempo();
            int removed=0, frames=0, rising=0, last=0;
            long time=1_000_000_000L;
            t.reset(time);
            for (int n=0;n<1000;n++) {
                ByteBuffer b=tone(n,hz);
                int cut=t.process(b,9,time+n*10000000L);
                if (n<80) check(cut==0);
                removed+=cut;
                check(b.remaining()==(480-cut)*4);
                while (b.hasRemaining()) {
                    int x=b.getShort(), y=b.getShort();
                    check(x == -y);
                    if (last<=0 && x>0) rising++;
                    last=x;
                    frames++;
                }
            }
            check(removed>9000 && removed<=14400 && removed+frames==480000);
            check(Math.abs(rising*48000.0/frames-hz)<1.0);
            check(t.process(tone(1,hz),2,time+10000000000L)==0);
            System.out.println("tempo "+hz+" Hz measured "+rising*48000.0/frames+" removed "+removed);
        }
        MacTempo t=new MacTempo();
        byte[] raw=new byte[1920];
        new Random(7).nextBytes(raw);
        ByteBuffer b=ByteBuffer.wrap(raw.clone());
        check(t.splice(b,288)==0 && b.equals(ByteBuffer.wrap(raw)));
        check(!new MacPerformance(true,true,true,true).catchUp);
        check(!new MacPerformance(true,true,true,true,false,true,false,true,true).catchUp);
    }
}
