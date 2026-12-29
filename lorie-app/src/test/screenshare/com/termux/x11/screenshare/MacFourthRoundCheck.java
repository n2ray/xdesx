// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

public final class MacFourthRoundCheck {
    private static void check(boolean value) {
        if (!value) throw new AssertionError();
    }
    private static final long MS=1000000L;
    static final class TestSink implements MacPcmPlayer.Sink {
        final AtomicInteger resets=new AtomicInteger();
        public void anchor(int s,int t,long d,long n,long a) { throw new AssertionError(); }
        public void reset(int n) { resets.incrementAndGet(); }
    }
    static final class Device implements MacPcmPlayer.Output {
        volatile boolean fail, starve, blocked;
        volatile int count, closes, starts, last;
        final CountDownLatch first=new CountDownLatch(1);
        public int write(ByteBuffer data) {
            first.countDown();
            if (fail) throw new IllegalStateException("disconnected");
            if (blocked) return 0;
            int n=Math.min(120,data.remaining()/4);
            for (int i=0;i<n;i++) last=data.getInt();
            count+=n;
            return n;
        }
        public int capacity() { return 1440; }
        public int burst() { return 192; }
        public int underruns() { return starve ? 3 : 0; }
        public void start() { starts++; }
        public boolean timestamp(long[] stamp) { return false; }
        public void close() { closes++; }
    }
    static final class Factory implements MacPcmPlayer.Factory {
        final Device nativeOut=new Device(), track=new Device();
        boolean unavailable, routed;
        public boolean systemOutput() { return !routed; }
        public MacPcmPlayer.Output open(boolean useNative) {
            if (!useNative) return track;
            if (unavailable) throw new UnsatisfiedLinkError();
            return nativeOut;
        }
    }
    static void send(MacPcmPlayer p,int mark) {
        ByteBuffer data=ByteBuffer.allocate(1920);
        while (data.hasRemaining()) data.putInt(mark);
        data.flip();
        p.offer(data,1,mark,true);
        data.putInt(0,0); // producer can reuse memory before the writer starts
    }
    static void waitFor(MacPcmPlayer p,Device output,int frames) throws Exception {
        for (int i=0;i<500 && output.count<frames;i++) { p.check(); Thread.sleep(2); }
        check(output.count==frames);
    }
    public static void main(String[] args) throws Exception {
        MacJitter jitter=new MacJitter();
        long t=1000*MS;
        jitter.decoded(t,480);
        jitter.decoded(t+=70*MS,480);
        check(jitter.units()==8);
        jitter.starved(t);
        check(jitter.units()==9);
        for (int i=0;i<4000;i++) jitter.decoded(t+=10*MS,480);
        check(jitter.units()==2);
        jitter.starved(t);
        jitter.starved(t+1);
        check(jitter.units()==3);
        check(!new MacPerformance(false,true,true,true,true,true,true,true).nativeAudio);
        check(!new MacPerformance(true,true,true,true).splitAudio);
        MediaClock clock=new MediaClock();
        clock.lowDelay=clock.interactiveVideo=clock.splitAudio=true;
        clock.audio.update(1,1L<<32,0);
        clock.played(1,0,t+140*MS,t);
        clock.interact(t);
        check(clock.videoDeadline(t,t+140*MS)==t+5*MS);
        check(clock.videoDeadline(t,t+6*MS)==t);
        for (int test=0;test<4;test++) {
            Factory f=new Factory();
            f.unavailable=test==0;
            f.routed=test==1;
            f.nativeOut.fail=test==2;
            TestSink sink=new TestSink();
            MacPcmPlayer p=new MacPcmPlayer(f,true,sink);
            p.start();
            try {
                for (int i=1;i<=5;i++) send(p,i);
                Device d=test==3 ? f.nativeOut : f.track;
                waitFor(p,d,2400);
                check(d.last==5 && d.starts==1 && p.fallbacks==(test==3 ? 0 : 1));
                d.starve=true;
                for (int i=6;i<=12;i++) send(p,i);
                waitFor(p,d,5760);
                check(p.underruns==3 && p.drops==0);
                p.flush();
                for (int i=13;i<=16;i++) send(p,i);
                waitFor(p,d,7680);
                check(d.last==16 && d.closes==1);
            } finally { p.close(); check(p.awaitStop(1000)); }
            check(sink.resets.get()>=2);
        }
        Factory f=new Factory();
        f.track.blocked=true;
        MacPcmPlayer p=new MacPcmPlayer(f,false,new TestSink());
        p.start();
        try {
            for (int i=0;i<6;i++) send(p,i);
            check(f.track.first.await(1,TimeUnit.SECONDS));
            for (int i=0;i<200;i++) send(p,i);
            check(p.depth()==24 && p.drops>0);
            p.flush();
            f.track.blocked=false;
            for (int i=0;i<6;i++) send(p,888);
            waitFor(p,f.track,2880);
            check(f.track.last==888);
        } finally { p.close(); check(p.awaitStop(1000)); }
    }
}
