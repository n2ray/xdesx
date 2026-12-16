package com.termux.x11;

import io.github.n2ray.xdesx.video.VideoWire;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.ArrayDeque;

/** One active UDP offer. The producer never waits for a socket or for Reed-Solomon.
 * Only this thread touches the active sender's sequence, FEC scratch and idle state. */
final class VideoPump extends Thread {
    static final int CAPACITY = 5;
    private final long spacingNs;
    static final long MAX_AGE_NS = 90_000_000L;
    private static final long RETRY_NS = 750_000_000L;
    private final UdpSender path;
    private final VideoWire wire;
    private final ArrayDeque<Frame> queue = new ArrayDeque<>();
    private volatile boolean closed;
    volatile Exception failure;
    private boolean needKey = true, busy;
    private long nextRequest, nextSend, pulse, nextPulse;
    private int sent, dropped, peakDepth;
    private long peakNs, queuePeakNs, busyNs;

    private static final class Frame {
        final ByteBuffer data;
        final long pts, added;
        final int flags;
        Frame(ByteBuffer source, long pts, int flags, long now) {
            // The producer may release a codec buffer or reuse the Mac NAL array immediately.
            data = ByteBuffer.allocate(source.remaining());
            data.put(source.duplicate()).flip();
            this.pts = pts;
            this.flags = flags;
            added = now;
        }
    }

    // Allow scheduler jitter within a frame. A fixed 15 ms gap backs up 90/120 Hz
    // sources until the queue discards the entire chain and waits for another IDR.
    static long spacing(int fps) {
        // Timed waits can round up to a millisecond and wake late. Leave two
        // milliseconds of headroom at high refresh rates to absorb that overshoot.
        return fps <= 60 ? 15_000_000L : 1_000_000_000L / Math.min(120, fps) - 2_000_000L;
    }

    VideoPump(UdpSender path, VideoWire wire, int fps) {
        super("xdesx-video-udp");
        spacingNs = spacing(fps);
        this.path = path;
        this.wire = wire;
    }

    private void abandon() {
        dropped += queue.size();
        queue.clear();
        needKey = true;
    }

    synchronized void offer(ByteBuffer data, long pts, int flags) {
        if (closed || failure != null) return;
        long now = System.nanoTime();
        if ((flags & 2) != 0) {
            // A newer independent picture supersedes the whole unsent chain.
            dropped += queue.size();
            queue.clear();
            needKey = false;
        } else {
            if (queue.size() >= CAPACITY) abandon();
            if (needKey) { dropped++; return; }
        }
        queue.addLast(new Frame(data, pts, flags, now));
        peakDepth = Math.max(peakDepth, queue.size());
        notifyAll();
    }

    // Poll from the control loop. Never call back into the owner while holding this monitor.
    synchronized boolean refreshDue(long now) {
        if (!needKey || busy || closed || now < nextRequest) return false;
        nextRequest = now + RETRY_NS;
        return true;
    }

    // After activation both lastVideo and pulses use the same monotonic clock.
    // Probe deadlines and activeSince use uptime separately in the control loop.
    synchronized void pulse(long nowMs) {
        if (!closed && !busy && queue.isEmpty() && nowMs >= nextPulse) {
            nextPulse = nowMs + 50;
            pulse = nowMs;
            notifyAll();
        }
    }

    synchronized long takeBusy() {
        long value = busyNs;
        busyNs = 0;
        return value;
    }

    static final class Stats {
        int sent, dropped, depth;
        long sendNs, waitNs;
    }

    synchronized Stats drain() {
        Stats s = new Stats();
        s.sent = sent;
        s.dropped = dropped;
        s.depth = peakDepth;
        s.sendNs = peakNs;
        s.waitNs = queuePeakNs;
        sent = dropped = peakDepth = 0;
        peakNs = queuePeakNs = 0;
        return s;
    }

    synchronized void shutdown() {
        closed = true;
        queue.clear();
        notifyAll();
        // Owner closes the socket to unblock an in-flight send. Never join under writeLock.
    }

    @Override public void run() {
        try {
            while (true) {
                Frame f;
                long now, beat;
                synchronized (this) {
                    while (!closed && queue.isEmpty() && pulse == 0) wait();
                    if (closed) return;
                    now = System.nanoTime();
                    f = queue.peekFirst();
                    if (f != null) {
                        if (now - f.added > MAX_AGE_NS && (f.flags & 2) == 0) {
                            abandon();
                            continue;
                        }
                        long delay = nextSend - now;
                        if (delay > 0) {
                            wait(delay / 1_000_000L, (int)(delay % 1_000_000L));
                            continue;
                        }
                        queue.removeFirst();
                        queuePeakNs = Math.max(queuePeakNs, now - f.added);
                        nextSend = now + spacingNs;
                    }
                    busy = true;
                    beat = pulse;
                    pulse = 0;
                }
                if (f == null) {
                    path.idle(beat);
                } else {
                    ByteBuffer data = f.data;
                    if (wire != null) {
                        // format() takes the same monitor. A revoked worker cannot seal
                        // against the next epoch's AAD or reuse its nonce.
                        synchronized (wire) {
                            if (closed) return;
                            data = wire.seal(data, f.pts, f.flags);
                        }
                    }
                    if (closed) return;
                    path.send(data, f.pts, (f.flags & 2) != 0, now / 1_000_000L);
                }
                synchronized (this) {
                    busy = false;
                    if (f != null) {
                        long duration = System.nanoTime() - now;
                        sent++;
                        busyNs += duration;
                        peakNs = Math.max(peakNs, duration);
                    }
                }
            }
        } catch (IOException | RuntimeException | InterruptedException e) {
            if (!closed) failure = e;
        }
    }
}
