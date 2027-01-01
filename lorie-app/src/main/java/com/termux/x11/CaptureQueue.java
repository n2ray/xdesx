// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.concurrent.TimeUnit;

/** Wireless video and optional mixed PCM, one file writer. An incomplete GOP must never be followed by dependent frames. */
final class CaptureQueue<T> {
    private static final int MAX_BYTES = 12 * 1024 * 1024, MAX_FRAMES = 90;
    static final class Frame {
        final ByteBuffer data;
        final boolean key, audio;
        final long timeUs;
        Frame(ByteBuffer source, boolean key, long timeUs, boolean audio) {
            this.audio = audio;
            data = ByteBuffer.allocate(source.remaining());
            data.put(source.duplicate()).flip();
            this.key = key;
            this.timeUs = timeUs;
        }
    }

    private final ArrayDeque<Frame> frames = new ArrayDeque<>();
    private int bytes, videos, audioBytes;
    static final int RATE = 48000, PCM_BYTES_PER_SEC = RATE * 4;
    private long startUs, pcmBytes, pcmBase, lastPcmUs, lastVideoUs;
    private Object soundRoute;
    private boolean soundLost;
    private long first, previous = -1;
    private boolean closed, overflow;
    private T format;

    // Set before the queue is published. A different audio route must never join an existing movie.
    synchronized void withSound(Object route) { soundRoute = route; }
    synchronized boolean hasSound() { return soundRoute != null; }
    synchronized boolean soundLost() { return soundLost; }

    synchronized void soundEnded(Object route) {
        if (route != null && route == soundRoute && !closed) {
            soundLost = true;
            close();
        }
    }

    /** The receiver reuses its buffer immediately. Never wait for the AAC encoder on the sound thread. */
    synchronized void pcm(Object route, byte[] data, int length, long nowUs) {
        if (closed || route == null || route != soundRoute || format == null || length == 0) return;
        if (nowUs - lastVideoUs > 5_000_000) {
            soundEnded(route);
            return;
        }
        lastPcmUs = nowUs;
        if (audioBytes + length > 2 * PCM_BYTES_PER_SEC || length % 4 != 0) {
            overflow = true;
            close();
            return;
        }
        // Count stereo samples, not socket packets. Re-anchor after a real gap, not scheduling jitter.
        long elapsed = Math.max(0, nowUs - startUs - length * 1_000_000L / PCM_BYTES_PER_SEC);
        long pts = pcmBase + pcmBytes * 1_000_000L / PCM_BYTES_PER_SEC;
        if (pcmBytes == 0 || elapsed > pts + 80_000) {
            pcmBase = pts = elapsed;
            pcmBytes = 0;
        }
        frames.addLast(new Frame(ByteBuffer.wrap(data, 0, length), false, pts, true));
        pcmBytes += length;
        audioBytes += length;
        notifyAll();
    }

    synchronized T format() { return format; }
    synchronized boolean closed() { return closed; }
    synchronized boolean overflow() { return overflow; }

    /** Never waits for IO. False means stop the recording and drain the playable prefix. */
    synchronized boolean offer(ByteBuffer data, long timeUs, boolean key, T keyFormat) {
        if (closed || !data.hasRemaining() || (format == null && !key)) return true;
        if (videos >= MAX_FRAMES || data.remaining() > MAX_BYTES - bytes) {
            overflow = true;
            close();
            return false;
        }
        if (format == null) {
            if (keyFormat == null) return true;
            format = keyFormat;
            first = timeUs;
        }
        if (soundRoute != null) {
            lastVideoUs = System.nanoTime() / 1000;
            if (previous < 0) startUs = lastPcmUs = lastVideoUs;
            if (lastVideoUs - lastPcmUs > 1_500_000) {
                soundEnded(soundRoute);
                return false;
            }
        }
        previous = Math.max(previous + 1, timeUs - first);
        frames.addLast(new Frame(data, key, previous, false));
        videos++;
        bytes += data.remaining();
        notifyAll();
        return true;
    }

    synchronized Frame take(long timeoutMs) throws InterruptedException {
        long end = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(timeoutMs);
        while (!closed && frames.isEmpty()) {
            long left = end - System.nanoTime();
            if (left <= 0) { close(); break; }
            TimeUnit.NANOSECONDS.timedWait(this, left);
        }
        Frame next = frames.pollFirst();
        if (next != null) {
            if (next.audio) audioBytes -= next.data.remaining();
            else { videos--; bytes -= next.data.remaining(); }
        }
        return next;
    }

    synchronized void close() {
        closed = true;
        notifyAll();
    }
}
