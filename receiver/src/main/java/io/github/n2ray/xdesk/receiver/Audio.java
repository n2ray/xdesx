package io.github.n2ray.xdesk.receiver;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.AudioTimestamp;
import android.util.Log;
import android.os.Build;

import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * PCM from the phone through AudioTrack. Its own thread, so a blocking write never holds up the video sharing the
 * socket. Bound the total duration, including blocks inside a blocking write and inside AudioTrack.
 */
final class Audio extends Thread {
    private int budgetFrames;
    private final BurstGuard guard = new BurstGuard();
    volatile int emptyEvents, extraMs;
    private volatile long primeUntilNs;
    private final BufferPolicy policy = new BufferPolicy();
    private long nextSampleNs;
    final java.util.concurrent.atomic.AtomicInteger inputDrops = new java.util.concurrent.atomic.AtomicInteger();
    volatile int underruns = -1, droppedBlocks, writeErrors, bufferMs;
    private boolean monitor = Build.VERSION.SDK_INT >= 24;

    // The active source samples hardware. The audio writer never waits for network I/O.
    static final class BufferPolicy {
        static final int BASE_MS = 32, MAX_MS = 56;
        private int target = BASE_MS, lastCount;
        private long changed;

        int update(long now, int count) {
            if (count > lastCount) {
                target = Math.min(MAX_MS, target + 8);
                changed = now;
            } else if (target > BASE_MS && now - changed >= 8_000_000_000L) {
                target -= 8;
                changed = now;
            }
            lastCount = count;
            return target;
        }
    }

    // Some TV tracks expose neither underrun counts nor a writable buffer size.
    // Observe the hardware play head and use a bounded, software-only reserve.
    static final class BurstGuard {
        private int extra;
        private long changed, lastWrite;
        private boolean started, primed;
        int emptyEvents;
        long primeUntil;

        int update(long now, long backlog, int frames, int rate, int base, boolean legacy) {
            if (backlog >= rate / 50) primed = true;
            boolean empty = legacy && started && backlog == 0 && (primed || now - lastWrite >= 15_000_000L);
            boolean full = backlog > 0 && backlog + frames > base + rate * extra / 1000;
            if (empty) {
                emptyEvents++;
                primed = false;
                // Only the writer waits, and only on a dry track. TCP stays responsive.
                primeUntil = now + 10_000_000L;
            }
            if (empty || full) {
                extra = Math.min(24, extra + 8);
                changed = now;
            } else if (extra > 0 && now - changed >= 8_000_000_000L) {
                extra -= 8;
                changed = now;
            }
            started = true;
            lastWrite = now;
            return extra;
        }
    }

    private int requestedMs = BufferPolicy.BASE_MS;
    private void sampleBuffer(long now) {
        if (!monitor || now < nextSampleNs || Build.VERSION.SDK_INT < 24) return;
        nextSampleNs = now + 250_000_000L;
        try {
            underruns = track.getUnderrunCount();
            int target = policy.update(now, underruns);
            if (target == requestedMs) return;
            int actual = track.setBufferSizeInFrames(rate * target / 1000);
            if (actual > 0) {
                requestedMs = target;
                budgetFrames = budget(rate, actual);
                bufferMs = actual * 1000 / rate;
            }
        } catch (RuntimeException unsupported) {
            underruns = -1;
            monitor = false;
        }
    }

    private final AudioTrack track;
    private final int rate, frameBytes;
    private final LinkedBlockingQueue<byte[]> queue = new LinkedBlockingQueue<>();
    private long submitted, lastHead;
    private volatile boolean quit;

    private Audio(AudioTrack track, int rate, int frameBytes, int bufferFrames) {
        super("audio");
        this.track = track;
        this.rate = rate;
        this.frameBytes = frameBytes;
        // A device may insist on a larger startup threshold. Always leave room to prime it.
        budgetFrames = budget(rate, bufferFrames);
        bufferMs = bufferFrames * 1000 / rate;
    }

    /** Null when the format is not one this version knows */
    static Audio create(int rate, int channels, int encoding) {
        if (encoding != 1 || channels < 1 || channels > 2 || rate < 8000 || rate > 192000) {
            Log.w(MainActivity.TAG, "audio format not supported: " + rate + " " + channels + " " + encoding);
            return null;
        }
        int mask = channels == 2 ? AudioFormat.CHANNEL_OUT_STEREO : AudioFormat.CHANNEL_OUT_MONO;
        int frameBytes = 2 * channels;
        try {
            int min = AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT);
            if (min <= 0) return null;
            int capacityMs = Build.VERSION.SDK_INT >= 24 ? BufferPolicy.MAX_MS : 40;
            int capacity = Math.max(min, rate * frameBytes * capacityMs / 1000);
            AudioTrack t = new AudioTrack(
                    new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build(),
                    new AudioFormat.Builder().setSampleRate(rate).setChannelMask(mask)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build(),
                    capacity, AudioTrack.MODE_STREAM, 0);
            int frames = capacity / frameBytes;
            if (Build.VERSION.SDK_INT >= 24) {
                try {
                    int actual = t.setBufferSizeInFrames(rate * BufferPolicy.BASE_MS / 1000);
                    if (actual > 0) frames = actual;
                } catch (RuntimeException ignored) { }
            }
            try { t.play(); }
            catch (RuntimeException failed) { t.release(); throw failed; }
            Audio a = new Audio(t, rate, frameBytes, frames);
            a.start();
            return a;
        } catch (RuntimeException e) {
            Log.w(MainActivity.TAG, "audio: " + e);
            return null;
        }
    }

    volatile int backlogMs;
    final AvSync sync = new AvSync();
    private final AudioTimestamp hardware = new AudioTimestamp();
    private long nextHardware, hardwareEnd, hardwareFrame;
    private DirectAudio owner;
    private final Reserve reserve = new Reserve();
    private final Playout playout = new Playout();

    /** Tolerate a short catch-up burst, then converge without throwing away
     * an entire AAC/Opus unit for a small overflow. All arguments are frames. */
    static final class Playout {
        private long reliefUntil;
        private int lastUnderruns = -1;

        int fit(int count, long backlog, int budget, int rate, int underruns, long now) {
            if (lastUnderruns >= 0 && underruns > lastUnderruns) reliefUntil = now + 500_000_000L;
            lastUnderruns = underruns;
            int ceiling = budget + (now < reliefUntil ? rate / 100 : 0);
            long room = ceiling - backlog;
            if (room >= count) return count;
            return room >= count * 95L / 100 ? (int) room : 0;
        }

        void reset() { lastUnderruns = -1; reliefUntil = 0; }
    }

    // Estimate burst size from the arrival cadence of decoded 10 ms units.
    // Grow on a real gap, then decay gradually. This is a target, not a second buffer.
    static final class Reserve {
        private long previous, changed;
        private int ms = 32;
        int target(long now, int buffer) {
            long gap = now - previous;
            if (previous != 0 && gap > 20_000_000L) {
                ms = Math.max(ms, (int)Math.min(56L, gap / 1_000_000L + 10));
                changed = now;
            } else if (ms > 32 && now - changed >= 2_000_000_000L) {
                ms -= Math.min(4, ms - 32);
                changed = now;
            }
            previous = now;
            return Math.max(ms, Math.min(48, buffer - 8));
        }
    }

    boolean stereo48() { return rate == 48000 && frameBytes == 4 && !quit; }

    // Transfer ownership without joining a platform codec from the socket thread.
    synchronized void attach(DirectAudio next) {
        owner = next;
        playout.reset();
        primeUntilNs = 0;
        nextHardware = hardwareEnd = 0;
        sync.reset();
    }

    synchronized void direct(DirectAudio source, byte[] pcm, long pts, boolean mapped) {
        if (source == owner) {
            int mode = source.desktop ? (mapped ? 4 : 0) : (mapped ? 2 : 1);
            submit(pcm, 0, pcm.length, pts, mode);
        }
    }

    synchronized void write(byte[] data, int off, int len, long ptsUs) {
        if (owner == null) submit(data, off, len, ptsUs, 0);
    }

    // Leave room for normal write granularity and jitter. Correct a surplus
    // gradually (1–2%), or stretch by 1% at the low watermark after startup.
    static int adjust(int frames, int backlogMs, int targetMs, boolean playing) {
        if (!playing || frames < 100) return frames;
        int excess = backlogMs - targetMs;
        if (excess >= 10) return frames - frames / (excess >= 24 ? 50 : 100);
        if (backlogMs < 12 && backlogMs > 0) return frames + frames / 100;
        return frames;
    }

    // Signed PCM16 LE, one shared fractional position for every channel.
    static byte[] resample(byte[] data, int off, int frames, int count, int stride) {
        byte[] result = new byte[count * stride];
        if (count == frames) {
            System.arraycopy(data, off, result, 0, result.length);
            return result;
        }
        int scale = count - 1;
        for (int i = 0; i < count; i++) {
            long pos = (long)i * (frames - 1);
            int k = (int)(pos / scale), fraction = (int)(pos % scale);
            int left = off + k * stride, right = k + 1 < frames ? left + stride : left;
            for (int ch = 0; ch < stride; ch += 2) {
                int a = (data[left + ch] & 255) | data[left + ch + 1] << 8;
                int b = (data[right + ch] & 255) | data[right + ch + 1] << 8;
                int value = a + (int)((long)(b - a) * fraction / scale);
                result[i * stride + ch] = (byte)value;
                result[i * stride + ch + 1] = (byte)(value >> 8);
            }
        }
        return result;
    }

    static long advance(long played, int head, long submitted) {
        long next = played + ((head - played) & 0xffffffffL);
        // Ignore an implausible backward hardware sample, but allow a real 32-bit wrap.
        return next > submitted ? played : next;
    }

    static int budget(int rate, int bufferFrames) {
        // Preserve room for TCP bursts, including the block held by track.write().
        return Math.max(rate * 60 / 1000, bufferFrames + rate / 50);
    }

    private void submit(byte[] data, int off, int len, long ptsUs, int mode) {
        if (quit || len < frameBytes) return;
        long now = System.nanoTime();
        sampleBuffer(now);
        lastHead = advance(lastHead, track.getPlaybackHeadPosition(), submitted);
        long backlog = submitted - lastHead;
        backlogMs = (int)(backlog * 1000 / rate);
        extraMs = guard.update(now, backlog, len / frameBytes, rate, budgetFrames, underruns < 0);
        primeUntilNs = Math.max(primeUntilNs, guard.primeUntil);
        emptyEvents = guard.emptyEvents;
        int frames = len / frameBytes;
        int target = Math.max(24, Math.min(48, bufferMs - 8)) + extraMs / 2;
        if (mode != 0) {
            int reserveMs = reserve.target(now, bufferMs);
            target = Math.max(reserveMs - 6, sync.target(reserveMs, now));
            // Prime only after a real dry spell. The writer wakes as soon as the next two blocks arrive.
            if (backlog == 0 && submitted > 0 && now >= primeUntilNs)
                primeUntilNs = now + 18_000_000L;
        }
        int count = adjust(frames, backlogMs, target, lastHead > 0);
        if (mode != 0 && lastHead > 0 && backlogMs > 0 && backlogMs < target - 10)
            count = frames + frames / (backlogMs < 16 ? 50 : 100);
        int ceiling = budgetFrames + rate * extraMs / 1000;
        if (mode >= 2) {
            // Recover faster after bursts, while limiting continuous rate change.
            if (backlogMs > target + 24) count = Math.min(count, frames - frames / 32);
            count = playout.fit(count, backlog, ceiling, rate, underruns, now);
        }
        if (count == 0 || (mode < 2 && backlog > 0 && backlog + count > ceiling)) {
            droppedBlocks++;
            return;
        }
        byte[] copy = resample(data, off, frames, count, frameBytes);
        submitted += count;
        long end = now + (backlog + count) * 1_000_000_000L / rate;
        if (backlog == 0) hardwareEnd = 0;
        if (mode >= 2 && backlog > 0) {
            if (now >= nextHardware) {
                nextHardware = now + 50_000_000L;
                try {
                    if (track.getTimestamp(hardware)) {
                        hardwareEnd = hardware.nanoTime;
                        // Unwrap near the current play head, including a slightly older timestamp.
                        hardwareFrame = lastHead + (int)(hardware.framePosition - lastHead);
                    }
                } catch (RuntimeException unavailable) { hardwareEnd = 0; }
            }
            if (hardwareEnd != 0 && Math.abs(now - hardwareEnd) < 150_000_000L) {
                long prediction = hardwareEnd + (submitted - hardwareFrame) * 1_000_000_000L / rate;
                if (prediction >= now && prediction - now < 250_000_000L) {
                    end = prediction;
                    mode++;
                }
            }
        }
        sync.block(mode, ptsUs, end, now, Math.abs(frames - count));
        queue.offer(copy);
    }

    @Override
    public void run() {
        try { android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_AUDIO); }
        catch (RuntimeException ignored) { }
        try {
            while (!quit) {
                byte[] b = queue.poll(200, TimeUnit.MILLISECONDS);
                if (b == null) continue;
                while (!quit && queue.size() < 2) {
                    long remaining = primeUntilNs - System.nanoTime();
                    if (remaining <= 0) break;
                    TimeUnit.NANOSECONDS.sleep(Math.min(remaining, 1_000_000L));
                }
                for (int off = 0; off < b.length && !quit;) {
                    int n = track.write(b, off, Math.min(b.length - off, rate / 200 * frameBytes));
                    if (n <= 0) { writeErrors++; quit = true; break; }
                    off += n;
                }
            }
        } catch (RuntimeException failed) {
            writeErrors++;
            quit = true;
            Log.w(MainActivity.TAG, "audio write: " + failed);
        } catch (InterruptedException e) {
            // Closing
        }
    }

    void close() {
        quit = true;
        interrupt();
        try {
            join(1000);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        track.release();
    }
}
