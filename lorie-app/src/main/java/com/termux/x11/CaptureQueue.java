// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.concurrent.TimeUnit;

/** One wireless encoder, one file writer. An incomplete GOP must never be followed by dependent frames. */
final class CaptureQueue<T> {
    private static final int MAX_BYTES = 12 * 1024 * 1024, MAX_FRAMES = 90;
    static final class Frame {
        final ByteBuffer data;
        final boolean key;
        final long timeUs;
        Frame(ByteBuffer source, boolean key, long timeUs) {
            data = ByteBuffer.allocate(source.remaining());
            data.put(source.duplicate()).flip();
            this.key = key;
            this.timeUs = timeUs;
        }
    }

    private final ArrayDeque<Frame> frames = new ArrayDeque<>();
    private int bytes;
    private long first, previous = -1;
    private boolean closed, overflow;
    private T format;

    synchronized T format() { return format; }
    synchronized boolean closed() { return closed; }
    synchronized boolean overflow() { return overflow; }

    /** Never waits for IO. False means stop the recording and drain the playable prefix. */
    synchronized boolean offer(ByteBuffer data, long timeUs, boolean key, T keyFormat) {
        if (closed || !data.hasRemaining() || (format == null && !key)) return true;
        if (frames.size() >= MAX_FRAMES || data.remaining() > MAX_BYTES - bytes) {
            overflow = true;
            close();
            return false;
        }
        if (format == null) {
            if (keyFormat == null) return true;
            format = keyFormat;
            first = timeUs;
        }
        previous = Math.max(previous + 1, timeUs - first);
        frames.addLast(new Frame(data, key, previous));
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
        if (next != null) bytes -= next.data.remaining();
        return next;
    }

    synchronized void close() {
        closed = true;
        notifyAll();
    }
}
