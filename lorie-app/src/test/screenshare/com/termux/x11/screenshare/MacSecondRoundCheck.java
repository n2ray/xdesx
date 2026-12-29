// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

public final class MacSecondRoundCheck {
    private static final long MS=1_000_000L,T=30000*MS;
    private static void require(boolean b){if(!b)throw new AssertionError();}
    private static MacRateTrial trial(int fps,int arrivalFps,boolean repeated) {
        MacRateTrial r=new MacRateTrial();
        r.start(3,5);
        r.submitting(4,100);
        require(r.rendered(100));
        for (int i=0;i<500;i++)
            r.sample(4,Integer.MAX_VALUE-1000+(repeated ? i/2 : i)*24000/fps,
                    24000,T+i*1_000_000_000L/arrivalFps);
        return r;
    }
    public static void main(String[] args) {
        MacRateTrial slow=trial(60,60,false);
        require(!slow.proven() && !slow.withdraw(6,false) && slow.withdraw(6,true) && !slow.high());
        require(!trial(60,120,false).proven());
        require(!trial(120,60,false).proven());
        require(!trial(120,120,true).proven());
        MacRateTrial fast=trial(120,120,false);
        require(fast.proven() && !fast.withdraw(5,true) && fast.withdraw(7,false));
        require(!fast.withdraw(7,false));
        require(MacPlayout.hasPcm(false,480) && MacPlayout.hasPcm(true,0) && !MacPlayout.hasPcm(false,0));
        MacPlayout p=new MacPlayout();
        p.start(T);
        require(!p.advancing(0,T-MS,4000,T));
        require(!p.advancing(0,T,3840,T));
        require(!p.advancing(0,T+10*MS,3840,T+10*MS));
        require(p.advancing(480,T+20*MS,4320,T+20*MS));
        require(p.speakerTime(4320)==T+100*MS && !p.stale(T+21*MS) && p.stale(T+322*MS));
        require(!p.advancing(50000,T+30*MS,4400,T+30*MS));
        p.start(T+40*MS);
        long wrap=1L<<32;
        require(!p.advancing(wrap-240,T+50*MS,wrap+480,T+50*MS));
        require(p.advancing(240,T+60*MS,wrap+720,T+60*MS));
        require(p.speakerTime(wrap+720)==T+70*MS);
        require(p.refill(1,wrap+500,480,3840) && p.primeBase==wrap+500);
        require(!p.refill(1,wrap+500,500,3840) && !p.refill(2,10000,5000,3840));
        MediaClock c=new MediaClock();
        c.lowDelay=true;
        c.audio.update(2,1L<<32,0);c.video.update(1,1L<<32,0);
        c.video.update(1,2L<<32,24000);
        c.played(2,0,T+200*MS,T);
        require(c.audioTarget(1,0,T)==T+200*MS);
        c.pointer(1,1,1,T);c.pointer(1,2,1,T+MS);c.interact(T);
        for(int i=1;i<200;i++){c.submitted(i,T);c.released(i,T+3*MS);}
        long wait=c.videoDeadline(T,T+200*MS)-T;
        require(wait>=176*MS && wait<=182*MS);
        c.resetPlayout();
        require(c.videoDeadline(T,T+200*MS)==T && c.audioTarget(1,0,T)==0);
        c.video.clear();require(c.video.rateHz()==0 && c.video.time(1,0,24000)==0);
    }
}
