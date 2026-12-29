// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

public final class MacThirdRoundCheck {
    private static void check(boolean value) { if (!value) throw new AssertionError(); }
    public static void main(String[] args) {
        MacAudioBuffer b=new MacAudioBuffer(true);
        check(b.fast() && b.targetFrames()==1920 && b.primeFor(1920)==960);
        check(b.primeFor(960)==1 && b.primeFor(1024)==64);
        check(b.observe(1,1000,false) && b.primeFor(2880)==1920);
        check(!b.observe(2,1200,false) && b.observe(3,1700,false));
        check(!b.fast() && b.targetFrames()==3840 && b.primeFor(3840)==2880);
        check(!b.observe(3,40000,false) && b.observe(3,40000,true) && b.fast());
        check(b.observe(3,70000,true) && !b.observe(3,100000,true));
        check(!new MacPerformance(false,false,false,false,true,true).interactiveVideo);
        check(!new MacPerformance(true,true,true,true).fastAudio);
        MediaClock clock=new MediaClock();
        clock.lowDelay=true;
        clock.audio.update(1,1L<<32,0);
        long ms=1000000,t=30000*ms;
        clock.played(1,0,t+140*ms,t);
        clock.interact(t);
        check(clock.videoDeadline(t,t+140*ms)>t+100*ms);
        clock.interactiveVideo=true;
        check(clock.videoDeadline(t-50*ms,t+90*ms)==t-50*ms);
        check(clock.videoDeadline(t+200*ms,t+340*ms)==t+200*ms);
        check(clock.videoDeadline(t+300*ms,t+440*ms)==t+320*ms);
        check(clock.videoDeadline(t+900*ms,t+1040*ms)==t+1032*ms);
        clock.resetPlayout();
        check(clock.videoDeadline(t,t)==t);
    }
}
