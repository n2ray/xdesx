// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.os.Process;
import com.termux.x11.AudioRoute;
import java.nio.ByteBuffer;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.locks.LockSupport;

/** Bounded PCM handoff. No device I/O, sleeping or retained codec buffers on the producer. */
final class MacPcmPlayer implements Runnable {
    interface Output {
        int write(ByteBuffer data); // advances the byte cursor, returns stereo frames
        int capacity();
        int burst();
        int underruns();
        void start();
        boolean timestamp(long[] stamp);
        default void checkRoute() {}
        default void restoreReserve() {}
        default int callbacks() { return 0; }
        default int padding() { return 0; }
        default int shortages() { return 0; }
        void close();
    }
    interface Factory {
        Output open(boolean useNative);
        boolean systemOutput();
    }
    interface Sink {
        void anchor(int source,int stamp,long due,long now,long decoded);
        void reset(int underruns);
    }

    private static final long MS=1_000_000L;
    private static final int LIMIT=24;
    private static final class Block {
        final ByteBuffer data=ByteBuffer.allocateDirect(4*AudioPlayout.FRAME*2);
        int epoch,source,stamp;
        long decoded;
        boolean sound;
    }
    private final ArrayBlockingQueue<Block> free=new ArrayBlockingQueue<>(LIMIT+1);
    private final ArrayBlockingQueue<Block> ready=new ArrayBlockingQueue<>(LIMIT);
    private final Thread writer=new Thread(this,"mac-pcm-output");
    private final MacJitter jitter=new MacJitter();
    private final Factory factory;
    private final Sink sink;
    private final MacPlayout position=new MacPlayout();
    private final long[] hardware=new long[2];
    private boolean preferNative;
    private MacTempo tempo;
    volatile long removedFrames, inputFrames;
    volatile int callbacks, padding, shortages;
    private volatile boolean closed;
    private volatile int epoch;
    private volatile RuntimeException failure;
    volatile int underruns, capacity, burst, backend, fallbacks;
    volatile boolean playing;
    volatile long drops, written, maxWriteNs;
    private Output out;
    private long started, nextStamp, lastStamp, nextRoute, lastRefill;
    private int priorCount;
    private boolean priming=true;

    MacPcmPlayer(AudioRoute route,boolean nativeAudio,boolean catchUp,Sink sink) {
        this(new Factory() {
            public Output open(boolean useNative) {
                return useNative ? MacNativeAudio.create() : new MacTrackOutput(route);
            }
            public boolean systemOutput() { return route.usesSystemOutput(); }
        },nativeAudio,sink);
        if (catchUp) tempo=new MacTempo();
    }
    MacPcmPlayer(Factory factory,boolean nativeAudio,Sink sink) {
        this.factory=factory;
        this.sink=sink;
        preferNative=nativeAudio;
        for (int i=0;i<=LIMIT;i++) free.add(new Block());
    }
    void start() { writer.start(); }
    int depth() { return ready.size(); }
    private final MacJitter.Guard guard=new MacJitter.Guard();
    int reserve() {
        int n=jitter.units();
        return backend==2 ? guard.target(n,burst) : n;
    }
    void check() { if (failure!=null) throw failure; }
    void offer(ByteBuffer pcm,int source,int stamp,boolean sound) {
        check();
        if (closed || !pcm.hasRemaining()) return;
        int n=pcm.remaining();
        if (n%4!=0 || n>8*AudioPlayout.FRAME) throw new IllegalStateException("PCM format");
        long now=System.nanoTime();
        jitter.decoded(now,n/4);
        Block b=free.poll();
        if (b==null) { drops++; return; }
        b.epoch=epoch;
        b.source=source;
        b.stamp=stamp;
        b.sound=sound;
        b.decoded=now;
        b.data.clear();
        b.data.put(pcm);
        b.data.flip();
        if (!ready.offer(b)) { drops++; free.add(b); }
    }

    // Only the producer flushes. Old in-flight blocks cannot publish a new anchor.
    synchronized void flush() {
        epoch++;
        Block b;
        while ((b=ready.poll())!=null) free.add(b);
        sink.reset(0);
    }
    void close() {
        closed=true;
        writer.interrupt();
    }
    boolean awaitStop(long millis) throws InterruptedException {
        writer.join(millis);
        return !writer.isAlive();
    }
    private void release() {
        playing=false;
        backend=0;
        priming=true;
        if (out!=null) {
            Output previous=out;
            out=null;
            previous.close();
        }
        written=started=lastStamp=nextStamp=nextRoute=lastRefill=0;
        priorCount=0;
    }
    private void fallback() {
        preferNative=false;
        fallbacks++;
        release();
        sink.reset(0);
    }
    private void open() {
        if (preferNative) {
            try {
                if (factory.systemOutput()) out=factory.open(true);
            } catch (LinkageError | RuntimeException unavailable) { out=null; }
            if (out==null) fallback();
        }
        if (out==null) out=factory.open(false);
        capacity=out.capacity();
        burst=out.burst();
        guard.reset();
        backend=preferNative ? 2 : 1;
        priorCount=out.underruns();
        if (tempo!=null) tempo.reset(System.nanoTime());
    }

    private void observe(Block block,long now) {
        if (now>=nextRoute) {
            if (preferNative && !factory.systemOutput()) throw new IllegalStateException("route");
            out.checkRoute();
            nextRoute=now+500*MS;
        }
        if (!playing) return;
        callbacks=out.callbacks();
        padding=out.padding();
        shortages=out.shortages();
        int count=out.underruns();
        if (count>priorCount) {
            int delta=count-priorCount;
            priorCount=count;
            underruns+=delta;
            jitter.starved(now);
            if (preferNative && guard.enabled(burst)) {
                guard.shortage(now);
                if (!guard.enabled(burst)) out.restoreReserve();
            }
            if (tempo!=null) tempo.reset(now);
            sink.reset(delta);
            position.start(now);
            lastStamp=0;
            started=now;
            // Some devices count multiple underruns during a single refill.
            // Never keep deferring the same PCM while the sink is empty.
            if (lastRefill==0 || now-lastRefill>500*MS) {
                lastRefill=now;
                priming=true;
            }
            return;
        }
        if (preferNative && now-(lastStamp==0 ? started : lastStamp)>1200*MS)
            throw new IllegalStateException("missing hardware clock");
        if (position.stale(now)) {
            sink.reset(0);
            position.start(now);
        }
        if (now<nextStamp || !out.timestamp(hardware) ||
                !position.advancing(hardware[0],hardware[1],written,now)) return;
        lastStamp=now;
        nextStamp=now+40*MS;
        long due=position.speakerTime(written);
        if (block.sound && Math.abs(due-now)<500*MS) synchronized (this) {
            if (!closed && epoch==block.epoch)
                sink.anchor(block.source,block.stamp,due,now,block.decoded);
        }
    }

    private void play(Block block) throws InterruptedException {
        long progress=System.nanoTime();
        boolean processed=false;
        while (!closed && block.epoch==epoch && block.data.hasRemaining()) {
            try {
                if (out==null) open();
                if (priming) {
                    // Hold the first block in this thread. Count it toward the reserve.
                    while (!closed && block.epoch==epoch && ready.size()+1<reserve()
                            && System.nanoTime()-block.decoded<100*MS) {
                        Thread.sleep(1);
                    }
                    if (closed || block.epoch!=epoch) return;
                    priming=false;
                    progress=System.nanoTime();
                }
                if (block.data.position()==0) {
                    observe(block,System.nanoTime());
                    if (priming) continue;
                }
                if (!processed) {
                    processed=true;
                    inputFrames+=block.data.remaining()/4;
                    if (tempo!=null && playing && block.sound)
                        removedFrames+=tempo.process(block.data,depth(),System.nanoTime());
                }
                long before=System.nanoTime();
                int frames=out.write(block.data);
                long after=System.nanoTime();
                maxWriteNs=Math.max(maxWriteNs,after-before);
                if (frames>0) {
                    progress=after;
                    written+=frames;
                }
                if (!playing && (written>=Math.min(capacity,Math.max(burst,AudioPlayout.FRAME)) || frames==0)) {
                    if (closed || block.epoch!=epoch) return;
                    out.start();
                    playing=true;
                    started=after;
                    position.start(after);
                }
                if (frames==0) {
                    if (after-progress>300*MS) throw new IllegalStateException("output stalled");
                    LockSupport.parkNanos(500000L);
                }
            } catch (RuntimeException | LinkageError error) {
                if (!preferNative) throw error;
                fallback();
                progress=System.nanoTime();
            }
        }
    }

    @Override public void run() {
        int current=epoch;
        long lastData=0;
        try {
            Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
            while (!closed) {
                Block b=ready.poll(10,TimeUnit.MILLISECONDS);
                try {
                    if (current!=epoch) { release(); current=epoch; sink.reset(0); }
                    if (b!=null && b.epoch==current) {
                        play(b);
                        lastData=System.nanoTime();
                    } else if (out!=null && System.nanoTime()-lastData>500*MS) {
                        release();
                        sink.reset(0);
                    }
                } finally {
                    if (b!=null) free.add(b);
                }
            }
        } catch (InterruptedException stopped) {
            Thread.currentThread().interrupt();
        } catch (RuntimeException | LinkageError error) {
            failure=new IllegalStateException("Mac PCM writer failed",error);
        } finally {
            release();
            sink.reset(0);
        }
    }
}
