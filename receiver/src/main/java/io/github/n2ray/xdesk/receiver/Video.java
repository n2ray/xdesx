package io.github.n2ray.xdesk.receiver;

import android.media.MediaCodec;
import android.media.MediaFormat;
import android.util.Log;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.concurrent.ConcurrentHashMap;

/**
 * MediaCodec decoding straight to the SurfaceView. One input owner at a time (TCP or UDP); a second thread
 * takes the decoded frames out and shows each one at once.
 */
final class Video {
    static final int H264 = 0x68323634, H265 = 0x68323635;
    static final int FLAG_CONFIG = 1, FLAG_KEY = 2;
    // A decoder that has had no free input buffer for this long is behind: drop frames until the next key frame
    private static final long INPUT_WAIT_US = 40_000;
    private static final long UDP_WAIT_US = 6_000;

    static final class Metrics {
        volatile int retries, timeouts, resets, stale, authRejects;
        volatile int keyWaits, lastKeyWaitMs, tailRequests;
        volatile int inputTenths, renderedTenths, pending, projectorMode;
        volatile String decoder = "";
    }
    private final Metrics metrics;
    private DecodePressure pressure;
    private boolean blocked;
    private long lastResetNs, waitStartedNs;

    interface Listener {
        void firstFrame(int epoch);
        default void refreshTail(int epoch) {}
        long presentation(long pts);
        default boolean clockedAudio() { return false; }
        default void rendered(int epoch, long pts, long timeNs) {}
        void timing(int epoch, int elapsedUs, int rendered);
        int activeOffer();
        void stats(int offer, int fpsTenths, int avgUs, int maxUs);

        void cannotDecode(int width, int height);
    }

    private final Surface surface;
    private final Listener listener;
    private MediaCodec codec;
    private Output output;
    private String mime;
    private int width, height, maxInput, epoch;
    long assembledNs;
    // The phone sends SPS/PPS once per format; kept so a reset decoder can start again from the next key frame
    private byte[] config;
    private boolean configQueued, needKey, broken, plainFormat, projector;

    Video(Surface surface, Listener listener, Metrics metrics) {
        this.metrics = metrics;
        this.surface = surface;
        this.listener = listener;
    }

    private int pendingCodec, pendingW, pendingH, pendingEpoch;
    private byte[] pendingConfig;
    private boolean switching;
    boolean moonlight, direct;

    // Leave the previous surface and codec alone until the replacement has
    // both authenticated parameter sets and an independent picture.
    void prepare(int codecId, int w, int h, int id) {
        switching = false;
        pendingConfig = null;
        if (codec == null || broken || (codecId != H264 && codecId != H265)) {
            format(codecId, w, h, id);
            return;
        }
        pendingCodec = codecId;
        pendingW = w;
        pendingH = h;
        pendingEpoch = id;
        switching = true;
    }

    void format(int codecId, int w, int h, int id) {
        pressure = new DecodePressure();
        blocked = false;
        lastResetNs = waitStartedNs = 0;
        // Reuse a healthy surface decoder at a same-codec source change. Flush old
        // references and timestamps before the new config + independent picture.
        boolean reuse = codec != null && output != null && !output.failed && w == width && h == height &&
                (codecId == H264 && Screen.AVC.equals(mime) || codecId == H265 && Screen.HEVC.equals(mime));
        if (reuse) {
            output.quit();
            if (!output.isAlive() && !output.failed) {
                try {
                    codec.flush();
                    epoch = id;
                    config = null;
                    startOutput();
                    return;
                } catch (RuntimeException ignored) { }
            }
        }
        epoch = id;
        release();
        config = null;
        broken = false;
        plainFormat = false;
        width = w;
        height = h;
        maxInput = Math.max(w * h, 1 << 20);
        if (codecId == H264) mime = Screen.AVC;
        else if (codecId == H265) mime = Screen.HEVC;
        else {
            mime = null;
            broken = true;
            Log.w(MainActivity.TAG, "unknown codec " + Integer.toHexString(codecId));
            listener.cannotDecode(w, h);
            return;
        }
        create();
    }

    /** Queues one VIDEO_FRAME. Returns true when the phone should send a key frame. */
    boolean frame(long pts, int flags, byte[] data, int len) {
        return frame(pts, flags, data, len, INPUT_WAIT_US);
    }

    boolean requestCatchUp() {
        return !switching && output != null && output.completed != 0 && !needKey
                && pressure.requestKey(System.nanoTime(), output.pending());
    }

    boolean datagramFrame(long pts, int flags, byte[] data, int len) {
        boolean missing = frame(pts, flags, data, len, (flags & FLAG_KEY) != 0 ? INPUT_WAIT_US : UDP_WAIT_US) || broken;
        if (missing && waitStartedNs == 0) {
            waitStartedNs = System.nanoTime();
            metrics.keyWaits++;
        }
        return missing;
    }

    private boolean frame(long pts, int flags, byte[] data, int len, long waitUs) {
        if (switching) {
            if ((flags & FLAG_CONFIG) != 0) {
                pendingConfig = Arrays.copyOf(data, len);
                return false;
            }
            // Both desktop and Mac send CSD separately after every VIDEO_FORMAT.
            // Never flush on an unauthenticated or incomplete handoff.
            if ((flags & FLAG_KEY) == 0 || pendingConfig == null) return true;
            switching = false;
            format(pendingCodec, pendingW, pendingH, pendingEpoch);
            config = pendingConfig;
            pendingConfig = null;
        }
        if (mime == null || broken) return false;
        if (output != null && output.failed) {
            Log.w(MainActivity.TAG, "decoder failed, resetting");
            release();
        }
        if (codec == null && !create()) return false;
        try {
            if ((flags & FLAG_CONFIG) != 0) {
                config = Arrays.copyOf(data, len);
                int r = queue(config, config.length, 0, MediaCodec.BUFFER_FLAG_CODEC_CONFIG, waitUs);
                configQueued = r == QUEUED;
                return r != QUEUED;
            }
            boolean key = (flags & FLAG_KEY) != 0;
            if (needKey && !key) return true;
            if (key && config != null && pressure.resyncAtKey(System.nanoTime(), output.pending())) {
                // A slow but still running decoder never triggers the stall watchdog.
                // Keep displaying until a safe boundary, then discard its old queue once.
                output.quit();
                if (output.isAlive() || output.failed) {
                    release();
                    if (!create()) return true;
                } else {
                    codec.flush();
                    startOutput();
                }
                metrics.resets++;
            }
            if (!configQueued) {
                if (config == null) return true;
                if (queue(config, config.length, 0, MediaCodec.BUFFER_FLAG_CODEC_CONFIG, waitUs) != QUEUED) return behind();
                configQueued = true;
            }
            int r = queue(data, len, pts, 0, waitUs, key);
            if (r == TOO_BIG) {
                // Input buffers are smaller than this frame: start again with room for it, once per size, as a
                // decoder that ignores the size asked for would only fail again
                if (maxInput >= len + len / 2) return behind();
                maxInput = len + len / 2;
                release();
                if (!create() || !key) return true;
                return frame(pts, flags, data, len, waitUs);
            }
            if (r != QUEUED) return behind();
            if (key && waitStartedNs != 0) {
                metrics.lastKeyWaitMs = (int)((System.nanoTime() - waitStartedNs) / 1_000_000L);
                waitStartedNs = 0;
            }
            blocked = false;
            needKey = false;
            return false;
        } catch (IllegalStateException e) {
            // CodecException is one: the decoder is unusable, the next frame makes a new one
            Log.w(MainActivity.TAG, "decoder error: " + e);
            release();
            return true;
        }
    }

    // A TCP fallback may follow an incomplete UDP reference chain.
    void requireKeyFrame() {
        needKey = true;
    }

    // Called only on the active UDP input thread, after a real input timeout.
    boolean recoverDecoder() {
        long now = System.nanoTime();
        if (!blocked || broken || config == null || codec == null ||
                (lastResetNs != 0 && now - lastResetNs < 10_000_000_000L)) return false;
        lastResetNs = now;
        blocked = false;
        metrics.resets++;
        release();
        needKey = true;
        configQueued = false;
        return true; // Recreate with cached CSD on the next keyframe.
    }

    private boolean behind() {
        needKey = true;
        return true;
    }

    private static final int QUEUED = 0, NO_BUFFER = 1, TOO_BIG = 2;

    private int queue(byte[] data, int len, long pts, int flags, long waitUs) {
        return queue(data, len, pts, flags, waitUs, false);
    }

    private int queue(byte[] data, int len, long pts, int flags, long waitUs, boolean key) {
        int i = codec.dequeueInputBuffer(waitUs);
        if (i < 0 && waitUs == UDP_WAIT_US) {
            // Retain this reference across a short stall. The UDP socket has its own reader.
            // Dropping one valid delta can strand a whole GOP waiting for the next IDR.
            metrics.retries++;
            i = codec.dequeueInputBuffer(26_000);
        }
        if (i < 0) {
            metrics.timeouts++;
            blocked = true;
            return NO_BUFFER;
        }
        ByteBuffer b = codec.getInputBuffer(i);
        if (b == null || b.capacity() < len) {
            codec.queueInputBuffer(i, 0, 0, 0, 0);
            return TOO_BIG;
        }
        b.clear();
        b.put(data, 0, len);
        if (flags == 0) output.received(pts, assembledNs, key);
        codec.queueInputBuffer(i, 0, len, pts, flags);
        return QUEUED;
    }

    private boolean create() {
        return create(Screen.lowLatencyDecoder(mime, width, height), moonlight);
    }

    private boolean create(String fast, boolean vendor) {
        try {
            codec = fast == null ? MediaCodec.createDecoderByType(mime) : MediaCodec.createByCodecName(fast);
            MediaFormat f = MediaFormat.createVideoFormat(mime, width, height);
            f.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, maxInput);
            if (!plainFormat) {
                f.setInteger("low-latency", 1);
                f.setInteger("priority", 0);
                f.setInteger("frame-rate", 60);
                if (android.os.Build.VERSION.SDK_INT >= 23)
                    f.setInteger(MediaFormat.KEY_OPERATING_RATE, 60);
                // Amlogic decoders hold about 5 frames (100 ms) before showing anything; this private key makes
                // them output each frame as it is decoded (Moonlight does the same)
                f.setInteger("vdec-lowlatency", 1);
                if (vendor) MoonlightCodec.configure(f, codec.getName());
            }
            codec.configure(f, surface, null, 0);
            codec.start();
        } catch (Exception e) {
            Log.w(MainActivity.TAG, "decoder " + mime + " " + width + "x" + height + ": " + e);
            releaseCodec();
            if (vendor) return create(fast, false);
            if (fast != null) return create(null, false);
            if (!plainFormat) {
                // Some decoders refuse keys they do not know
                plainFormat = true;
                return create(null, false);
            }
            broken = true;
            listener.cannotDecode(width, height);
            return false;
        }
        metrics.decoder = codec.getName();
        projector = vendor && !plainFormat && MoonlightCodec.projector(metrics.decoder);
        metrics.projectorMode = projector ? (android.os.Build.VERSION.SDK_INT >= 23 ? 2 : 1) : 0;
        Log.i(MainActivity.TAG, "decoder " + metrics.decoder + " " + mime + " " + width + "x" + height);
        startOutput();
        return true;
    }

    private void startOutput() {
        output = new Output(codec, listener, epoch, metrics, pressure);
        output.latest = moonlight;
        output.projector = projector;
        output.direct = direct;
        if (android.os.Build.VERSION.SDK_INT >= 23) {
            Output current = output;
            try {
                codec.setOnFrameRenderedListener((c, pts, time) -> {
                    current.rendered.incrementAndGet();
                    listener.rendered(current.epoch, pts, time);
                },
                        new android.os.Handler(android.os.Looper.getMainLooper()));
            } catch (RuntimeException ignored) { }
        }
        output.start();
        configQueued = false;
        needKey = true;
    }

    void release() {
        if (output != null) output.quit();
        output = null;
        releaseCodec();
    }

    private void releaseCodec() {
        if (codec == null) return;
        try {
            codec.stop();
        } catch (Exception e) {
            // Already failed: release anyway
        }
        codec.release();
        codec = null;
    }

    /**
     * Submit immediately during input, otherwise allow a bounded audio lead. Logs the time from
     * codec enqueue to output release every 2 seconds (logcat -s xdesk-receiver).
     */
    static final class Output extends Thread {
        private final MediaCodec codec;
        private final Listener listener;
        final java.util.concurrent.atomic.AtomicInteger rendered = new java.util.concurrent.atomic.AtomicInteger();
        private final int epoch;
        private final ConcurrentHashMap<Long, long[]> received = new ConcurrentHashMap<>();
        volatile boolean quit, failed;
        boolean latest, direct, projector;
        private volatile long submitted;
        private volatile long completed;
        private final DecodePressure.Tail tail = new DecodePressure.Tail();
        long pending() { return submitted - completed; }

        private final Metrics metrics;

        private final DecodePressure pressure;
        Output(MediaCodec codec, Listener listener, int id, Metrics metrics, DecodePressure pressure) {
            super("video-out");
            this.pressure = pressure;
            this.metrics = metrics;
            epoch = id;
            this.codec = codec;
            this.listener = listener;
        }

        void received(long pts, long assembled, boolean key) {
            // Dropped frames never come out; do not let their entries pile up
            if (received.size() > 120) received.clear();
            long now = System.nanoTime();
            long number = ++submitted;
            received.put(pts, new long[]{assembled, now, number});
            if (direct && !key) tail.delta(number, now);
        }

        @Override
        public void run() {
            if (latest || projector) {
                try { android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_DISPLAY); }
                catch (RuntimeException ignored) { /* Some TV firmwares disallow nice changes. */ }
            }
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            MediaCodec.BufferInfo newer = new MediaCodec.BufferInfo();
            long statStart = System.nanoTime(), sum = 0, max = 0, total = 0;
            int frames = 0, offer = listener.activeOffer();
            long inputStart = 0;
            boolean shown = false;
            while (!quit) {
                try {
                    int i = codec.dequeueOutputBuffer(info, 10_000);
                    if (i < 0) {
                        if (direct && !quit && tail.refresh(completed, System.nanoTime())) {
                            metrics.tailRequests++;
                            listener.refreshTail(epoch);
                        }
                        continue;
                    }
                    if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) {
                        codec.releaseOutputBuffer(i, false);
                        continue;
                    }
                    // Only skip *decoded* stale pictures if a newer output is already available.
                    // Never discard an encoded reference, the first picture, or the last still.
                    // Adapted from Moonlight Android MediaCodecDecoderRenderer's
                    // lowest latency mode. Bound draining so a busy codec still presents.
                    boolean clocked = listener.clockedAudio();
                    for (int drain = 0; shown && drain < (latest ? 8 : 4); drain++) {
                        // A decoded frame still ahead of the sound clock is not stale.
                        // Hand it to Surface immediately with its due time, never sleep here.
                        if (clocked && listener.presentation(info.presentationTimeUs) > System.nanoTime()) break;
                        long[] stamp = received.get(info.presentationTimeUs);
                        if (!latest && (stamp == null || System.nanoTime() - stamp[0] < 33_333_333L)) break;
                        int next = codec.dequeueOutputBuffer(newer, 0);
                        if (next < 0) break;
                        if ((newer.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) {
                            codec.releaseOutputBuffer(next, false);
                            break;
                        }
                        metrics.stale++;
                        received.remove(info.presentationTimeUs);
                        codec.releaseOutputBuffer(i, false);
                        i = next;
                        MediaCodec.BufferInfo old = info;
                        info = newer;
                        newer = old;
                    }
                    long due = listener.presentation(info.presentationTimeUs);
                    if ((latest || projector) && !direct && !clocked && due != 0) {
                        long[] stamp = received.get(info.presentationTimeUs);
                        if (stamp != null && System.nanoTime() - stamp[1] >= 16_666_667L)
                            due = 0; // Do not add a sync hold to a picture already one refresh late.
                    }
                    if (latest) codec.releaseOutputBuffer(i, due == 0 ? System.nanoTime() : due);
                    else if (due == 0) codec.releaseOutputBuffer(i, true);
                    else codec.releaseOutputBuffer(i, due);
                    if (!shown && !quit && !received.isEmpty()) {
                        shown = true;
                        listener.firstFrame(epoch);
                    }
                    long[] t = received.remove(info.presentationTimeUs);
                    long now = System.nanoTime();
                    int active = listener.activeOffer();
                    if (offer != active) {
                        offer = active;
                        statStart = now;
                        sum = max = total = 0;
                        frames = 0;
                        inputStart = submitted;
                        rendered.set(0);
                    }
                    if (t != null) {
                        long d = now - t[1];
                        completed = Math.max(completed, t[2]);
                        pressure.output(d, pending());
                        total += now - t[0];
                        sum += d;
                        max = Math.max(max, d);
                        frames++;
                    }
                    if (now - statStart >= 2_000_000_000L && frames > 0) {
                        int callbacks = rendered.getAndSet(0);
                        long inputs = submitted;
                        metrics.inputTenths = (int)Math.round((inputs - inputStart) * 1e10 / (now - statStart));
                        metrics.renderedTenths = android.os.Build.VERSION.SDK_INT >= 23
                                ? (int)Math.round(callbacks * 1e10 / (now - statStart)) : -1;
                        metrics.pending = (int)Math.max(0, inputs - completed);
                        inputStart = inputs;
                        listener.timing(epoch, (int)(total / frames / 1000), callbacks);
                        listener.stats(offer, (int) Math.round(frames * 1e10 / (now - statStart)),
                                (int) (sum / frames / 1000), (int) (max / 1000));
                        Log.i(MainActivity.TAG, String.format("decode avg %.1fms max %.1fms, %.1f fps",
                                sum / 1e6 / frames, max / 1e6, frames * 1e9 / (now - statStart)));
                        statStart = now;
                        sum = max = total = 0;
                        frames = 0;
                    }
                } catch (IllegalStateException e) {
                    if (!quit) failed = true;
                    break;
                }
            }
        }

        void quit() {
            quit = true;
            try {
                join(1000);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
    }
}
