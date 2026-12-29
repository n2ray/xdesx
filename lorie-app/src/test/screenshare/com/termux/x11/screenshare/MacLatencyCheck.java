// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public final class MacLatencyCheck {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }
    public static void main(String[] args) throws Exception {
        long ms=1000000, t=20000*ms;
        MacRateTrial rate=new MacRateTrial();
        java.nio.ByteBuffer mode=java.nio.ByteBuffer.allocate(12);
        mode.putDouble(0,60.0); mode.putInt(8,123);
        rate.mode(mode);
        check(mode.getDouble(0)==60 && !rate.pending());
        rate.start(4);rate.mode(mode);
        check(mode.getDouble(0)==120 && mode.getInt(8)==123);
        check(!rate.accepts(4) && rate.accepts(5) && rate.fallback() && !rate.fallback());
        mode.putDouble(0,60.0);mode.rewind();rate.mode(mode);check(mode.getDouble(0)==60);
        rate.start(6);rate.submitting(6,123);
        check(!rate.rendered(123) && rate.pending());
        rate.submitting(7,456);
        check(!rate.rendered(123) && rate.rendered(456) && !rate.fallback() && !rate.pending());
        CountDownLatch failure=new CountDownLatch(1);
        PictureQueue broken=new PictureQueue((a,b,c,d,e)->{throw new IllegalStateException();},
                error->failure.countDown());
        check(broken.put(new byte[1],1,0,0,0,1));
        check(failure.await(1,TimeUnit.SECONDS));
        broken.join();
        check(!broken.put(new byte[1],1,0,0,0,1));
        MediaClock clock=new MediaClock();
        clock.interact(t);
        check(clock.videoDeadline(t,t+200*ms)==t+200*ms);
        clock.lowDelay=true;
        check(clock.videoDeadline(t,t+200*ms)==t+192*ms);
        clock.interact(t);
        check(clock.videoDeadline(t,t+200*ms)==t+188*ms);
        check(clock.videoDeadline(t,t+10*ms)==t);
        for(int i=1;i<=650;i++) {
            long now=t+i*ms;
            long skew=now+200*ms-clock.videoDeadline(now,now+200*ms);
            check(skew>=8*ms && skew<=12*ms);
            if(i>=500)check(skew==8*ms);
        }
        MacAudioBuffer b=new MacAudioBuffer();
        check(b.targetFrames()==3840 && b.observe(1,1000,false) && b.targetFrames()==5760);
        check(!b.observe(2,1100,false));
        check(b.observe(3,1700,false) && b.observe(4,2400,false) && b.targetFrames()==9600);
        check(!b.observe(4,50000,false) && b.observe(4,50000,true) && b.targetFrames()==7680);
        CountDownLatch start=new CountDownLatch(1), go=new CountDownLatch(1),done=new CountDownLatch(40);
        List<Integer> order=new ArrayList<>();
        PictureQueue q=new PictureQueue((data,ns,flags,due,generation)->{
            start.countDown();
            try { go.await(); } catch(InterruptedException e) {throw new AssertionError(e);}
            check(data.length==1 && data[0]==ns && due==ns+1 && generation==5);
            order.add((int)ns); done.countDown();
        });
        byte[] scratch={0,7};
        check(q.put(scratch,1,0,1,1,5));
        check(start.await(1,TimeUnit.SECONDS));
        for(int i=1;i<17;i++) {
            scratch[0]=(byte)i;
            check(q.put(scratch,1,i,0,i+1,5));
        }
        go.countDown();
        for(int i=17;i<40;i++) {
            scratch[0]=(byte)i;
            check(q.put(scratch,1,i,0,i+1,5));
        }
        check(done.await(2,TimeUnit.SECONDS));
        for(int i=0;i<40;i++)check(order.get(i)==i);
        q.close();q.join();
        check(!q.put(scratch,1,0,0,0,0));
        CountDownLatch busy=new CountDownLatch(1);
        PictureQueue full=new PictureQueue((data,ns,flags,due,generation)->{
            busy.countDown();
            try { new CountDownLatch(1).await(); } catch (InterruptedException stopped) { }
        });
        check(full.put(scratch,1,0,0,0,0) && busy.await(1,TimeUnit.SECONDS));
        for(int i=0;i<16;i++)check(full.put(scratch,1,0,0,0,0));
        CountDownLatch returned=new CountDownLatch(1);
        Thread producer=new Thread(()->{
            if (!full.put(scratch,1,0,0,0,0)) returned.countDown();
        });
        producer.start();
        full.close();full.join();
        check(returned.await(1,TimeUnit.SECONDS));
        producer.join();
    }
}
