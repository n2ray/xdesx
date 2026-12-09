package com.termux.x11;

import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.content.Context;
import android.os.Build;
import android.os.ParcelFileDescriptor;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructPollfd;
import android.util.Log;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.Socket;

/**
 * 取 PCM（48k 16 位立体声）播放：内置 Linux 的 PipeWire FIFO（AudioPipe），或 PulseAudio 的 socket/端口。
 * 输出设备见 AudioRoute：有系统路由就跟着它，没有才对音轨指定设备。
 */
final class AudioPlayer {
    private static final String TAG = "XDesk";
    private static final int RATE = 48000;
    private static final long ROUTE_CHECK_MS = 500;
    private static final int FRAME = 4;
    private static final int BYTES_PER_MS = RATE * FRAME / 1000;
    private static final int CHUNK = 20 * BYTES_PER_MS;
    /**
     * What the track holds is the latency: the writes block when it is full, so it stays near full. It starts at
     * MIN_MS and grows by STEP_MS for each underrun while sound flows (the guest's PipeWire has no realtime priority:
     * idle it writes every 10 ms within ~4 ms, under load gaps reach 50-70 ms now and then), up to the capacity
     * TRACK_MS; SHRINK_MS without one gives a step back if the track never got that close to empty (30 s grew and shrank
     * the buffer by turns on the phone in 0.3.6, an underrun each time; the size is kept per output, AudioRoute). MIN_MS: one
     * PipeWire quantum (10 ms, xdesk-session) plus a FastMixer burst (4 ms) and the jitter of an idle phone. After an
     * underrun the track is filled up again before it plays on: one gap instead of a run of them at an empty buffer
     * (simulated with 50-70 ms stalls twice a minute: 20 underruns in 10 minutes against 93, 25 ms against 60).
     */
    private static final int MIN_MS = 20, STEP_MS = 5, TRACK_MS = 60, SHRINK_MS = 600_000;
    /** A FastMixer cycle (4 ms at 48 kHz): what the track must still hold when the next read comes. */
    private static final int BURST = 192;
    private static final int TRACK_BUFFER = TRACK_MS * BYTES_PER_MS;
    /**
     * An underrun after a pause between reads longer than the buffer plus this is a stall or the sound stopping: a
     * larger buffer would not have helped (a stalled PipeWire loses that time, it does not catch up), so no growth.
     */
    private static final int GAP_MS = 10;
    /**
     * Once per BACKLOG_MS, from what was not played yet (track, this read, FIFO/socket) before each write: its minimum
     * over the buffer size was never needed. Past SLACK (a burst, sound piled up) that is dropped at once, so the
     * latency comes back down; Termux's PulseAudio sends 300 ms bursts and right before each little is left, so they
     * are never cut. Past LOW it is clock drift (the guest's clock against the output's, ~90 ppm on HDMI: 4 frames a
     * second): NUDGE frames fewer, or more when even the maximum stayed LOW under the buffer size, where a 20 ms buffer
     * would otherwise run dry every few minutes (its margin over one quantum, a FastMixer burst and jitter is ~1 ms) or
     * grow by a 10 ms jump. They are spread one frame per read by stretching that read (stretch()): repeating the last
     * frame 8 times or cutting 8 off left a step in the wave once a second, heard as a light click (0.3.6 handoff).
     */
    private static final int BACKLOG_MS = 1000, SLACK = 5 * RATE / 1000, NUDGE = 8, LOW = 48,
            MAX_DRIFT = 4 * RATE / 1000;  // 4000 ppm: one frame per read of 256 at most, 0.4% for that read
    /**
     * PulseAudio's null-sink monitor sends digital silence for as long as the session lasts, PipeWire's FIFO nothing
     * while its sink is idle: either way, stop the track after this.
     */
    private static final int SILENCE_MS = 500, SILENCE_BYTES = SILENCE_MS * BYTES_PER_MS;

    private final int port;
    private final java.io.File socket;
    private volatile boolean running = true;
    private final AudioRoute route;
    private static final int NO_DEVICE = -1;
    /** 没有 Shizuku 时系统可能一直不理（实测接着 HDMI 时指定手机扬声器就是这样），试这么多次就停。 */
    private static final int MAX_REROUTES = 5;
    private int preferredId = NO_DEVICE, reroutes, loggedRoute = NO_DEVICE;
    private long lastRouteCheck;
    private volatile AudioTrack track;
    private final Context context;
    /** Whether sound is playing now: the state XdeskWake's AUDIO reason follows. */
    private boolean audioWake;
    private volatile java.io.Closeable connection;
    private final Thread thread;

    AudioPlayer(int port, AudioRoute route) {
        this(port, null, route);
    }

    AudioPlayer(java.io.File socket, AudioRoute route) {
        this(0, socket, route);
    }

    private AudioPlayer(int port, java.io.File socket, AudioRoute route) {
        this.socket = socket;
        this.port = port;
        this.route = route;
        this.context = route.context();
        thread = new Thread(new Runnable() {
            @Override public void run() { loop(); }
        }, "xdesk-audio");
        thread.start();
    }

    /**
     * Sound is playing: the CPU stays awake, or a phone that would otherwise sleep makes it stutter. Held only while a
     * track actually plays (XdeskWake), so a silent desktop never keeps the phone up — and it is one of the two
     * reasons the acceptance check allows with the screen off.
     */
    private void setAudioWake(boolean playing) {
        if (playing == audioWake) return;
        audioWake = playing;
        if (playing) XdeskWake.on(context, XdeskWake.Reason.AUDIO);
        else XdeskWake.off(context, XdeskWake.Reason.AUDIO);
    }

    /** Another X server shows now (XServers): its sound from now on. The loop connects again, through it. */
    void reconnect() {
        java.io.Closeable c = connection;
        if (c != null) try { c.close(); } catch (IOException ignored) { }
    }

    void close() {
        running = false;
        setAudioWake(false);
        thread.interrupt();
        java.io.Closeable c = connection;
        if (c != null) try { c.close(); } catch (IOException ignored) { }
    }

    /** 系统可能不理会启动前设的首选设备，所以边放边核对实际路由，不对就重设几次。 */
    private void checkRoute(AudioTrack t) {
        long now = System.currentTimeMillis();
        if (now - lastRouteCheck < ROUTE_CHECK_MS) return;
        lastRouteCheck = now;
        AudioDeviceInfo actual = t.getRoutedDevice();
        int actualId = actual != null ? actual.getId() : NO_DEVICE;
        if (actualId != loggedRoute) {
            loggedRoute = actualId;
            int type = actual != null ? actual.getType() : NO_DEVICE;
            if (type != routedType && type != NO_DEVICE) route.playerOutput(type);
            routedType = type;
            // What this output needed before: from there, not from the floor again (an underrun or two per session)
            int learned = route.learnedBuffer(routedType);
            if (learned > target) target = resize(t, learned);
            Log.i(TAG, "audio routed to type " + (actual != null ? actual.getType() : NO_DEVICE)
                    + ", low latency=" + (t.getPerformanceMode() == AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                    + ", buffer frames=" + t.getBufferSizeInFrames() + ", session=" + t.getAudioSessionId());
        }
        AudioDeviceInfo want = route.coversSystem() ? null : route.playerDevice();
        int wantId = want != null ? want.getId() : NO_DEVICE;
        if (wantId != preferredId) {
            preferredId = wantId;
            reroutes = 0;
            t.setPreferredDevice(want);
            return;
        }
        if (want == null || actualId == wantId) {
            reroutes = 0;
            return;
        }
        if (reroutes > MAX_REROUTES) return;
        if (++reroutes > MAX_REROUTES) {
            Log.w(TAG, "audio stays on type " + (actual != null ? actual.getType() : NO_DEVICE) + ", wanted " + want.getType() + ", giving up");
            route.reportNotHonoured();
            return;
        }
        Log.i(TAG, "reroute audio to " + want.getType());
        t.setPreferredDevice(null);
        t.setPreferredDevice(want);
    }

    /** The track's buffer size in frames, learned per output (AudioRoute keeps it for the next session). */
    private int target = MIN_MS * RATE / 1000;
    private int routedType = NO_DEVICE;

    private int learn(AudioTrack t, int frames) {
        int r = resize(t, frames);
        if (routedType != NO_DEVICE) route.learnBuffer(routedType, r);
        return r;
    }

    /** Sets the buffer size between the floor and the capacity; the size the track took. */
    private static int resize(AudioTrack t, int frames) {
        int r = t.setBufferSizeInFrames(Math.max(MIN_MS * RATE / 1000, Math.min(frames, TRACK_BUFFER / FRAME)));
        return r > 0 ? r : t.getBufferSizeInFrames();
    }

    private AudioTrack newTrack() {
        int min = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        AudioTrack t = new AudioTrack.Builder()
            .setAudioAttributes(new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_UNKNOWN)
                .build())
            .setAudioFormat(new AudioFormat.Builder()
                .setSampleRate(RATE)
                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .build())
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .setBufferSizeInBytes(Math.max(min, TRACK_BUFFER))
            .build();
        // Without a fast track (Bluetooth, some outputs) the mixer takes 20 ms at a time: start at the capacity there
        if (t.getPerformanceMode() != AudioTrack.PERFORMANCE_MODE_LOW_LATENCY) target = TRACK_BUFFER / FRAME;
        // A new player (each Ubuntu session) starts where the last one on this output ended up, before the prefill
        if (routedType == NO_DEVICE) routedType = route.lastPlayerOutput();
        if (routedType != NO_DEVICE) target = Math.max(target, route.learnedBuffer(routedType));
        target = resize(t, target);
        // play() comes after the prefill anyway; at the floor this never exceeds the buffer size, which would never start
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            t.setStartThresholdInFrames(Math.min(MIN_MS * RATE / 1000, t.getBufferSizeInFrames()));
        AudioDeviceInfo want = route.coversSystem() ? null : route.playerDevice();
        reroutes = 0;
        loggedRoute = NO_DEVICE;
        lastRouteCheck = 0;
        preferredId = want != null ? want.getId() : NO_DEVICE;
        t.setPreferredDevice(want);
        return t;
    }

    private static final class Connection implements java.io.Closeable {
        final FileDescriptor fd;
        /** PipeWire's, non-blocking (AudioPipe); sockets block. */
        final boolean fifo;
        /** Only for available(); the descriptor is raw's. */
        final FileInputStream in;
        private final ParcelFileDescriptor raw;

        Connection(ParcelFileDescriptor raw) throws IOException {
            this.raw = raw;
            fd = raw.getFileDescriptor();
            in = new FileInputStream(fd);
            try {
                fifo = OsConstants.S_ISFIFO(Os.fstat(fd).st_mode);
            } catch (ErrnoException e) {
                raw.close();
                throw e.rethrowAsIOException();
            }
        }

        @Override public void close() throws IOException {
            raw.close();
        }
    }

    /** Through the X server when only it can reach the sound (Termux's PulseAudio). The port is only there with an older xdesk command. */
    private Connection connect() throws IOException {
        if (socket != null) return new Connection(AudioPipe.open(socket.getPath()));
        ICmdEntryInterface x = MainActivity.verifiedServer;
        if (x != null) {
            try {
                ParcelFileDescriptor fd = x.getAudioConnection();
                if (fd != null) return new Connection(fd);
            } catch (android.os.RemoteException | RuntimeException e) {
                Log.d(TAG, "audio: " + e);
            }
        }
        try (Socket s = new Socket()) {
            s.setTcpNoDelay(true);
            s.connect(new InetSocketAddress("127.0.0.1", port), 1000);
            return new Connection(ParcelFileDescriptor.fromSocket(s));
        }
    }

    /** Bytes read, 0 at the end (the writer is gone), -1 for none now (a non-blocking FIFO). Only after poll, or on a FIFO. */
    private static int read(FileDescriptor fd, byte[] b, int off, int len) throws IOException {
        try {
            return Os.read(fd, b, off, len);
        } catch (ErrnoException e) {
            if (e.errno == OsConstants.EAGAIN || e.errno == OsConstants.EINTR) return -1;
            throw e.rethrowAsIOException();
        }
    }

    /** True when nothing came for SILENCE_MS. */
    private static boolean quiet(StructPollfd[] poll) throws IOException {
        while (true) { // a signal must not turn into a blocking read on a quiet socket
            poll[0].revents = 0;
            try {
                return Os.poll(poll, SILENCE_MS) == 0;
            } catch (ErrnoException e) {
                if (e.errno != OsConstants.EINTR) throw e.rethrowAsIOException();
            }
        }
    }

    /** Drops up to this many bytes, whole frames only (左右声道才不会错位). */
    private static void discard(FileDescriptor fd, long bytes, byte[] scratch) throws IOException {
        bytes -= bytes % FRAME;
        while (bytes > 0) {
            int r = read(fd, scratch, 0, (int) Math.min(bytes, scratch.length));
            if (r <= 0) return;
            bytes -= r;
        }
    }

    private static boolean isSilent(byte[] b, int off, int len) {
        for (int i = off; i < off + len; i++)
            if (b[i] != 0)
                return false;
        return true;
    }

    /**
     * in's n stereo frames (16-bit LE) as m frames into out, by linear interpolation: the first and the last frame stay
     * as they are, so the wave goes on without a step into the next read. One frame in a read of 5-20 ms is a pitch
     * change of 0.1-0.4% for that read, not heard. Returns m.
     */
    static int stretch(byte[] in, int n, byte[] out, int m) {
        long den = m - 1, num = n - 1;
        for (int j = 0; j < m; j++) {
            long pos = j * num;  // in units of 1/den frames
            int i = (int) (pos / den), f = (int) (pos % den);
            int i2 = Math.min(i + 1, n - 1);
            for (int ch = 0; ch < 2; ch++) {
                int a = (short) ((in[i * FRAME + ch * 2] & 0xff) | (in[i * FRAME + ch * 2 + 1] << 8));
                int b = (short) ((in[i2 * FRAME + ch * 2] & 0xff) | (in[i2 * FRAME + ch * 2 + 1] << 8));
                int v = (int) (a + (long) (b - a) * f / den);
                out[j * FRAME + ch * 2] = (byte) v;
                out[j * FRAME + ch * 2 + 1] = (byte) (v >> 8);
            }
        }
        return m;
    }

    /** 这条音轨现在是否因外屏隐私静音；新音轨从有声开始。 */
    private boolean coverQuiet;

    private void loop() {
        // A late wake-up here is a gap in the sound: the priority AudioTrack's own callback threads get
        try {
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);
        } catch (RuntimeException e) {
            Log.w(TAG, "audio priority: " + e);
        }
        byte[] buf = new byte[CHUNK], scratch = new byte[CHUNK + FRAME];
        StructPollfd[] poll = { new StructPollfd() };
        poll[0].events = (short) OsConstants.POLLIN;
        while (running) {
            try (Connection c = connect()) {
                connection = c;
                if (!running) break;
                Log.i(TAG, "audio connected");
                FileDescriptor fd = c.fd;
                poll[0].fd = fd;
                // A FIFO keeps what nobody read (PipeWire's: up to 64 KiB, a third of a second): old sound
                discard(fd, c.in.available(), scratch);
                AudioTrack t = newTrack();
                track = t;
                coverQuiet = false;
                try {
                    int have = 0, n;
                    // written: bytes of the prefill; frames: since the last flush, against the play head (0 after one)
                    // lowest: the least not played, right before a read went in, since the buffer size last changed
                    int written = 0, frames = 0, underruns = 0, minUnplayed = 0, maxUnplayed = 0;
                    int lowest = Integer.MAX_VALUE;
                    boolean playing = false;
                    // drift: frames still to add (> 0) or take away (< 0) for clock drift, one per read (stretch())
                    int drift = 0, windows = 0;
                    long inFrames = 0, rateSince = 0;
                    long silent = 0, lastRead = 0, window = 0, steady = 0;
                    while (running) {
                        // Sound playing or not, once per read: the AUDIO wake lock follows the track, not the session
                        setAudioWake(playing);
                        if (quiet(poll)) {
                            // PipeWire writes nothing while its sink is idle: the track would play underruns for good
                            if (playing || written > 0) {
                                t.pause();
                                t.flush();
                                playing = false;
                                written = frames = 0;
                            }
                            window = 0;
                            // A FIFO whose writer never came (no PipeWire holds it) is never reported by poll: ask it
                            // (bytes this read gets are sound: kept, frame alignment depends on it)
                            n = c.fifo ? read(fd, buf, have, buf.length - have) : -1;
                            if (n == 0) break;
                            if (n < 0) continue;
                        } else n = read(fd, buf, have, buf.length - have);
                        if (n == 0) break;
                        if (n < 0) continue;
                        have += n;
                        int whole = have - have % FRAME;
                        long nowMs = android.os.SystemClock.elapsedRealtime();
                        long gap = nowMs - lastRead;
                        boolean flowing = gap < target * 1000L / RATE + GAP_MS;
                        lastRead = nowMs;
                        if (whole > 0) {
                            if (isSilent(buf, 0, whole))
                                silent += whole;
                            else
                                silent = 0;

                            if (silent >= SILENCE_BYTES) {
                                // 整段静音（null sink 的监视输出）：暂停并丢掉，不占着音轨空放
                                if (playing) {
                                    t.pause();
                                    t.flush();
                                    playing = false;
                                    written = frames = 0;
                                }
                                window = 0;
                            } else {
                                // 外屏隐私盖着：音量 0，流照常走（SoundCover）
                                boolean quiet = SoundCover.covered();
                                if (quiet != coverQuiet) {
                                    coverQuiet = quiet;
                                    t.setVolume(quiet ? 0f : 1f);
                                }
                                int offset = 0, end = whole, prefill = target * FRAME;
                                byte[] src = buf;
                                if (playing) {
                                    // 积压太多就丢掉，保持声音和画面同步 (BACKLOG_MS): all not played yet, this read too
                                    int head = t.getPlaybackHeadPosition(), queued = frames - head;
                                    // A head that jumped (the track rebuilt for another output) would read as a
                                    // backlog for good: take the track as full then
                                    if (queued < 0 || queued > TRACK_BUFFER / FRAME + NUDGE) {
                                        frames = head + target;
                                        queued = target;
                                    }
                                    int unplayed = queued + (whole + c.in.available()) / FRAME;
                                    if (rateSince == 0) rateSince = nowMs;
                                    else inFrames += whole / FRAME;
                                    if (window == 0) {
                                        window = nowMs;
                                        minUnplayed = maxUnplayed = unplayed;
                                    }
                                    minUnplayed = Math.min(minUnplayed, unplayed);
                                    maxUnplayed = Math.max(maxUnplayed, unplayed);
                                    lowest = Math.min(lowest, unplayed - whole / FRAME);
                                    if (nowMs - window >= BACKLOG_MS) {
                                        window = 0;
                                        int excess = minUnplayed - target;
                                        if (excess > SLACK) {
                                            int cut = Math.min(excess, whole / FRAME);
                                            end = whole - cut * FRAME;
                                            discard(fd, (long) (excess - cut) * FRAME, scratch);
                                        } else if (excess > LOW) {
                                            drift = -Math.min(excess - LOW + NUDGE, MAX_DRIFT);
                                        } else if (maxUnplayed < target - LOW
                                                && t.getPerformanceMode() == AudioTrack.PERFORMANCE_MODE_LOW_LATENCY) {
                                            // As much as is missing: 8 a second (170 ppm) was too little on the
                                            // phone, the guest's sound came short by more and drained 60 ms
                                            drift = Math.min(target - LOW - maxUnplayed + NUDGE, MAX_DRIFT);
                                        }
                                        if (++windows % 10 == 0) {
                                            long ms = nowMs - rateSince;
                                            Log.i(TAG, "audio in " + (inFrames * 1000 / Math.max(1, ms) - RATE) * 1_000_000 / RATE
                                                    + " ppm, unplayed " + minUnplayed + "-" + maxUnplayed + " of " + target);
                                            inFrames = 0;
                                            rateSince = nowMs;
                                        }
                                    }
                                    if (drift != 0 && end == whole && whole / FRAME >= 64) {
                                        int step = drift > 0 ? 1 : -1;
                                        end = stretch(buf, whole / FRAME, scratch, whole / FRAME + step) * FRAME;
                                        src = scratch;
                                        drift -= step;
                                    }
                                } else { drift = 0; rateSince = 0; inFrames = 0; }
                                while (running) {
                                    if (!playing && written >= prefill) {
                                        t.play();
                                        playing = true;
                                        underruns = t.getUnderrunCount();  // the starved end of the last sound
                                        if (steady == 0) steady = nowMs;
                                    }
                                    if (offset == end) break;
                                    int count = playing ? end - offset : Math.min(end - offset, prefill - written);
                                    int bytes = t.write(src, offset, count, AudioTrack.WRITE_BLOCKING);
                                    if (bytes <= 0) throw new IOException("audio write: " + bytes);
                                    offset += bytes;
                                    frames += bytes / FRAME;
                                    if (!playing) written += bytes;
                                }
                                if (playing && t.getUnderrunCount() != underruns) {
                                    underruns = t.getUnderrunCount();
                                    // Starved: what the track holds now is about this read. Fill it up to the buffer
                                    // size again before playing on (one gap, not a run of small ones at an empty
                                    // buffer); a larger one if this was jitter, not the sound stopping
                                    if (flowing) {
                                        target = learn(t, target + STEP_MS * RATE / 1000);
                                        Log.i(TAG, "audio underrun " + underruns + ", buffer " + target * 1000 / RATE + " ms");
                                    } else {
                                        Log.i(TAG, "audio underrun " + underruns + " after " + gap + " ms without sound");
                                    }
                                    t.pause();
                                    playing = false;
                                    written = end;
                                    steady = nowMs;
                                    lowest = Integer.MAX_VALUE;
                                    window = 0;
                                } else if (playing && nowMs - steady >= SHRINK_MS && target > MIN_MS * RATE / 1000) {
                                    // Only with room for it: else the step back would be the next underrun
                                    if (lowest - STEP_MS * RATE / 1000 >= BURST) {
                                        target = learn(t, target - STEP_MS * RATE / 1000);
                                        Log.i(TAG, "audio buffer " + target * 1000 / RATE + " ms");
                                    }
                                    steady = nowMs;
                                    lowest = Integer.MAX_VALUE;
                                }
                            }
                            if (playing)
                                checkRoute(t);
                        }
                        System.arraycopy(buf, whole, buf, 0, have - whole);
                        have -= whole;
                    }
                } finally {
                    track = null;
                    t.release();
                }
            } catch (IOException e) {
                Log.d(TAG, "audio: " + e.getMessage());
            }
            try {
                Thread.sleep(1000);
            } catch (InterruptedException e) {
                break;
            }
        }
    }
}
