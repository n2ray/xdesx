package com.termux.x11;

/**
 * One wireless sound route. PipeWire spends one credit per period, including
 * silence. Use the existing 48 kHz capture cadence to return credits instead
 * of feeding a second AudioTrack. Never wait on the capture/network thread.
 */
final class LinuxPcm {
    private static final int BLOCK = 240 * 4;
    private final byte[] ring = new byte[3 * BLOCK];
    private int head, size;
    private boolean closed;
    private long activeUntil;
    private long nextUs;
    private boolean primed;
    private long retryNs;
    private int periodBytes;
    int shortReads;
    long startUs;

    synchronized void close() {
        closed = true;
        size = 0;
        notifyAll();
    }

    // Only the Linux producer may wait. A stalled or replaced route returns
    // ownership to the normal player rather than blocking Linux indefinitely.
    synchronized boolean put(byte[] pcm, int bytes) {
        if (closed || bytes <= 0 || bytes % 4 != 0 || bytes > ring.length) return false;
        long now = System.nanoTime();
        if (retryNs != 0 && now < retryNs) return false;
        periodBytes = bytes;
        long deadline = now + 40_000_000L;
        while (!closed && size + bytes > ring.length) {
            long left = deadline - System.nanoTime();
            if (left <= 0) {
                // Use local mixing for a second, retaining the Opus lane.
                retryNs = System.nanoTime() + 1_000_000_000L;
                size = 0;
                primed = false;
                activeUntil = nextUs = 0;
                return false;
            }
            try { wait(Math.max(1L, left / 1_000_000L)); }
            catch (InterruptedException stopped) {
                Thread.currentThread().interrupt();
                return false;
            }
        }
        if (closed) return false;
        int tail = (head + size) % ring.length;
        int n = Math.min(bytes, ring.length - tail);
        System.arraycopy(pcm, 0, ring, tail, n);
        System.arraycopy(pcm, n, ring, 0, bytes - n);
        size += bytes;
        return true;
    }

    synchronized boolean closed() { return closed; }
    synchronized int queuedUs() { return size * 1000 / (48 * 4); }

    // The PTS is the start of this block on the phone display clock.
    // Suppress scheduling jitter without allowing a stall to skew future PTS.
    synchronized boolean mix(byte[] android, long nowUs, boolean muted) {
        if (closed) return false;
        if (size < BLOCK || (!primed && size < 2 * BLOCK && size + periodBytes <= ring.length)) {
            if (primed) shortReads++;
            primed = false;
            return false;
        }
        primed = true;
        startUs = Math.abs(nowUs - nextUs) > 15_000L ? nowUs : nextUs + (nowUs - nextUs) / 8;
        nextUs = startUs + 5000;
        for (int i = 0; i < BLOCK; i += 2) {
            int sample = (ring[head] & 255) | ring[head + 1] << 8;
            head = (head + 2) % ring.length;
            if (muted || sample == 0) continue;
            if (sample > 8 || sample < -8) activeUntil = nowUs + 250_000L;
            int value = sample + ((android[i] & 255) | android[i + 1] << 8);
            value = Math.max(-32768, Math.min(32767, value));
            android[i] = (byte)value;
            android[i + 1] = (byte)(value >> 8);
        }
        size -= BLOCK;
        notifyAll();
        // Silence from a running Linux server must not delay Android interaction.
        return !muted && nowUs < activeUntil;
    }
}
