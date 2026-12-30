// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** Small, pitch-synchronous overlap-add on the writer, never on the hardware callback.
 * Both channels share the splice. Leave unmatched transients alone. */
final class MacTempo {
    private static final int FRAMES=480, CROSS=128, MIN=48, MAX=288;
    private static final long MS=1_000_000L;
    private final short[] pcm=new short[FRAMES*2];
    private long since, cooldown;
    private int valley=Integer.MAX_VALUE, credit;
    private boolean armed;

    void reset(long now) {
        since=now;
        valley=Integer.MAX_VALUE;
        credit=0;
        armed=false;
        cooldown=now+800*MS;
    }

    int process(ByteBuffer data,int depth,long now) {
        if (now<cooldown || data.remaining()!=FRAMES*4 || data.position()!=0) return 0;
        if (since==0) since=now;
        valley=Math.min(valley,depth);
        if (now-since>=400*MS) {
            armed=valley>=4;
            valley=depth;
            since=now;
        }
        if (!armed || depth<=3) {
            credit=0;
            return 0;
        }
        // At most 3% of input frames over time. Do not spend idle credit in a burst.
        credit=Math.min(MAX*10,credit+144);
        if (credit<MAX*10) return 0;
        int removed=splice(data,credit/10);
        credit-=removed*10;
        return removed;
    }

    int splice(ByteBuffer data,int budget) {
        if (data.remaining()!=FRAMES*4 || data.position()!=0 || budget<MIN) return 0;
        data.order(ByteOrder.LITTLE_ENDIAN);
        for (int i=0;i<pcm.length;i++) pcm[i]=data.getShort(2*i);
        int start=32, best=0;
        long energy=0;
        for (int i=2*start;i<2*(start+CROSS);i++) energy+=(long)pcm[i]*pcm[i];
        // Normalized similarity penalizes unequal levels as well as phase error.
        double score=.88;
        for (int lag=MIN;lag<=Math.min(MAX,budget);lag++) {
            long cross=0,other=0;
            for (int i=2*start;i<2*(start+CROSS);i++) {
                int x=pcm[i], y=pcm[i+2*lag];
                cross+=(long)x*y;
                other+=(long)y*y;
            }
            double similarity=energy+other==0 ? 1 : 2.0*cross/(energy+other);
            if (similarity>score) { score=similarity; best=lag; }
        }
        if (best==0) return 0;
        for (int frame=start;frame<FRAMES-best;frame++) {
            int w=Math.min(CROSS,frame-start+1);
            for (int ch=0;ch<2;ch++) {
                int i=frame*2+ch;
                int value=(pcm[i]*(CROSS-w)+pcm[i+2*best]*w)/CROSS;
                data.putShort(i*2,(short)value);
            }
        }
        data.limit(4*(FRAMES-best));
        return best;
    }
}
