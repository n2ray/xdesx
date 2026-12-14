package com.termux.x11;

import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.SystemClock;
import android.util.Log;

import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * 内置 Linux 的声音：xdesk-audiod 的时钟化设备（linux/audio/README.md）。它不是 FIFO 读取者，而是设备的另一端 ——
 * 每一段（period）都是 guest 在"手机这边还有空"之后才做的，空位由这里按 AudioTrack 实际吃掉的量告诉它。所以 guest 的
 * 图跟着 DAC 走：没有漂移、没有 resample、没有 stretch，延迟就是这个 buffer。
 *
 * 协议：8 字节头（kind, param，小端）+ param 字节的负载。收到的 HELLO 说格式，PCM 是每段 period 帧；发出的 CREDIT
 * 是"我还能放这么多帧"（开场是 track 容量，之后每段一次），LAT 是量到的真实输出延迟，RESET 让 guest 丢掉旧音轨的积压，
 * ROUTE 是声音现在去的 Android 设备。
 *
 * 只有这里看得见 DAC：延迟用 AudioTrack.getTimestamp 算（写进去但还没播出来的帧 + 时间戳），不是猜的。buffer 的
 * 大小由 AudioBuffer 决定：从最小的三档开始，欠载就按一倍半长大到 40 ms 为止，安静两分钟给回一档。
 */
final class AudioSink implements AutoCloseable {
    private static final String TAG = "xdesx";
    private static final int RATE = 48000, CHANNELS = 2, FRAME = 4;
    private static final long ROUTE_MS = 250, LATENCY_MS = 250;

    /* xdesk-audiod -> app */
    private static final int MSG_HELLO = 1, MSG_PCM = 2, MSG_MIC = 3, MSG_BYE = 4;
    /* app -> xdesk-audiod */
    private static final int MSG_CREDIT = 1, MSG_LAT = 2, MSG_RESET = 3, MSG_ROUTE = 4;

    /** Where the phone's microphone is wanted: LinuxMic turns the recorder on and off with this. */
    interface Mic {
        void want(boolean on);
    }

    private final File socket;
    private final AudioRoute route;
    private final Mic mic;
    private final Thread thread;
    private volatile boolean running = true;
    private volatile AudioTrack track;
    private volatile LocalSocket connection;

    private int period = 256;                           /* the guest's period, from HELLO */
    /** periods in the AudioTrack: what latency is made of, learnt across reconnects (AudioBuffer) */
    private AudioBuffer buffer;
    private long written;                               /* frames given to the track */
    private long sendLatency, lastRoute, lastLog;
    private int routedType = -1, reportedType = -1;
    private boolean coverQuiet;

    AudioSink(File socket, AudioRoute route, Mic mic) {
        this.socket = socket;
        this.route = route;
        this.mic = mic;
        thread = new Thread(this::loop, "xdesk-audio");
        thread.start();
    }

    /** 另一个 X server 上来了（XServers）；连接重开一次，声音跟着走。 */
    void reconnect() {
        LocalSocket s = connection;
        if (s != null) try { s.close(); } catch (IOException ignored) { }
    }

    @Override public void close() {
        running = false;
        reconnect();
        thread.interrupt();
    }

    // ---- plumbing ------------------------------------------------------------------------------------

    private LocalSocket connect() throws IOException {
        IOException last = null;
        while (running) {
            LocalSocket s = new LocalSocket();
            try {
                s.connect(new LocalSocketAddress(socket.getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
                return s;
            } catch (IOException e) {
                last = e;
                try { s.close(); } catch (IOException ignored) { }
                try { Thread.sleep(1000); } catch (InterruptedException i) { break; }
            }
        }
        throw last != null ? last : new IOException("audio: closed");
    }

    private static void readFully(InputStream in, byte[] b, int len) throws IOException {
        int off = 0;
        while (off < len) {
            int n = in.read(b, off, len - off);
            if (n < 0) throw new EOFException();
            off += n;
        }
    }

    private static int readInt(InputStream in, byte[] b) throws IOException {
        readFully(in, b, 4);
        return (b[0] & 0xff) | (b[1] & 0xff) << 8 | (b[2] & 0xff) << 16 | (b[3] & 0xff) << 24;
    }

    private static void send(OutputStream out, int kind, int param, byte[] payload) throws IOException {
        byte[] h = new byte[8];
        ByteBuffer.wrap(h).order(ByteOrder.LITTLE_ENDIAN).putInt(kind).putInt(param);
        out.write(h);
        if (payload != null && param > 0) out.write(payload, 0, param);
        out.flush();
    }

    // ---- the track -----------------------------------------------------------------------------------

    private AudioTrack newTrack() {
        int min = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        int bytes = Math.max(min, buffer.periods() * period * FRAME);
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
            .setBufferSizeInBytes(bytes)
            .build();
        resize(t);
        written = 0;
        // The device's own quantum belongs in this line: read against it, a latency says whether the track or the
        // device holds the delay
        Log.i(TAG, "audio track " + held(t) + " ms (" + buffer.periods() + " x " + period + " frames), native "
                + route.nativeFrames() + " frames");
        AudioDeviceInfo want = route.coversSystem() ? null : route.playerDevice();
        t.setPreferredDevice(want);
        routedType = -1;
        return t;
    }

    /** Give the track the size the policy asks for, and take back what it got: a device may hold more than asked. */
    private void resize(AudioTrack t) {
        t.setBufferSizeInFrames(buffer.periods() * period);
        buffer.device(t.getBufferCapacityInFrames() / period, t.getBufferSizeInFrames() / period);
    }

    /** 延迟：写进去还没播的帧（playhead）+ 时间戳给的设备延迟。AudioTrack 是唯一知道 DAC 的地方。 */
    private long latencyUs(AudioTrack t) {
        android.media.AudioTimestamp ts = new android.media.AudioTimestamp();
        long head = t.getPlaybackHeadPosition() & 0xffffffffL;
        long queued = written - head;
        if (queued < 0) queued = 0;
        long us = queued * 1_000_000L / RATE;
        if (t.getTimestamp(ts)) {
            long playedAt = ts.framePosition & 0xffffffffL;
            long ahead = written - playedAt;
            if (ahead >= 0 && ahead < RATE * 2L) {
                long byStamp = (System.nanoTime() - ts.nanoTime) / 1000 + ahead * 1_000_000L / RATE;
                if (byStamp > 0) us = Math.max(us, byStamp);
            }
        }
        return us;
    }

    private void checkRoute(AudioTrack t, OutputStream out) throws IOException {
        long now = SystemClock.elapsedRealtime();
        if (now - lastRoute < ROUTE_MS) return;
        lastRoute = now;
        AudioDeviceInfo actual = t.getRoutedDevice();
        int type = actual != null ? actual.getType() : -1;
        if (type != routedType) {
            routedType = type;
            if (type >= 0) {
                route.playerOutput(type);
                Log.i(TAG, "audio routed to type " + type + ", low latency="
                        + (t.getPerformanceMode() == AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                        + ", buffer frames=" + t.getBufferSizeInFrames());
            }
        }
        if (type != reportedType) {
            reportedType = type;
            byte[] name = route.shortLabel().getBytes(java.nio.charset.StandardCharsets.UTF_8);
            send(out, MSG_ROUTE, name.length, name);
        }
        AudioDeviceInfo want = route.coversSystem() ? null : route.playerDevice();
        int wantId = want != null ? want.getId() : -1;
        int actualId = actual != null ? actual.getId() : -1;
        if (wantId >= 0 && actualId != wantId) {
            /* 系统没把声音放到选的那个设备上：重建音轨，设备在什么时候换都要 1 秒内跟过去 */
            Log.i(TAG, "reroute audio to " + want.getType() + " from " + type);
            t.setPreferredDevice(null);
            t.setPreferredDevice(want);
        }
    }

    // ---- the loop ------------------------------------------------------------------------------------

    private void loop() {
        byte[] pcm = new byte[0];
        byte[] hdr = new byte[4];
        try {
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);
        } catch (RuntimeException e) {
            Log.w(TAG, "audio priority: " + e);
        }
        while (running) {
            LocalSocket s = null;
            AudioTrack t = null;
            try {
                s = connect();
                connection = s;
                if (!running) break;
                InputStream in = s.getInputStream();
                OutputStream out = s.getOutputStream();
                Log.i(TAG, "audio connected");
                /* HELLO: the device says what it gives, so a format nobody understands is a clear failure */
                int kind = readInt(in, hdr), len = readInt(in, hdr);
                byte[] hello = new byte[Math.max(0, Math.min(len, 128))];
                readFully(in, hello, hello.length);
                String[] w = new String(hello, java.nio.charset.StandardCharsets.US_ASCII).split(" ");
                if (kind != MSG_HELLO || w.length < 5 || Integer.parseInt(w[1]) != RATE
                        || Integer.parseInt(w[2]) != CHANNELS || !"s16le".equals(w[3])) {
                    throw new IOException("audio: unexpected device " + new String(hello));
                }
                period = Integer.parseInt(w[4]);
                if (pcm.length < period * FRAME) pcm = new byte[period * FRAME];
                if (buffer == null) buffer = new AudioBuffer(period, RATE, route.nativeFrames());

                t = newTrack();
                track = t;
                coverQuiet = false;
                long underruns = 0;
                sendLatency = 0;
                reportedType = -1;
                boolean bypass = WirelessDisplay.linuxPcm() != null && period <= 480;
                if (!bypass) prime(t, in, out, pcm);

                while (running) {
                    send(out, MSG_CREDIT, period, null);
                    int n = nextPeriod(t, in, pcm);
                    if (n < 0) break;
                    long now = SystemClock.elapsedRealtime();
                    LinuxPcm direct = period <= 480 ? WirelessDisplay.linuxPcm() : null;
                    if (direct != null && SoundCover.covered()) java.util.Arrays.fill(pcm, 0, n, (byte)0);
                    if (direct != null && direct.put(pcm, n)) {
                        if (!bypass) {
                            t.pause();
                            t.flush();
                            written = 0;
                            bypass = true;
                            sendLatency = 0;
                        }
                        if (now - sendLatency >= LATENCY_MS) {
                            sendLatency = now;
                            send(out, MSG_LAT, direct.queuedUs(), null);
                        }
                        if (now - lastLog >= 5000) {
                            lastLog = now;
                            Log.i(TAG, "Linux PCM direct queued_us=" + direct.queuedUs());
                        }
                        continue;
                    }
                    if (bypass) {
                        bypass = false;
                        sendLatency = 0;
                        coverQuiet = SoundCover.covered();
                        t.setVolume(coverQuiet ? 0f : 1f);
                        // Start with the period already read, then resume normal credits.
                        int first = t.write(pcm, 0, n, AudioTrack.WRITE_BLOCKING);
                        if (first <= 0) throw new IOException("resume audio: " + first);
                        written = first / FRAME;
                        t.play();
                        underruns = t.getUnderrunCount() & 0xffffffffL;
                        Log.i(TAG, "Linux audio returned to AudioTrack");
                        continue;
                    }
                    boolean covered = SoundCover.covered();
                    if (covered != coverQuiet) {
                        coverQuiet = covered;
                        t.setVolume(covered ? 0f : 1f);
                    }
                    int bytes = t.write(pcm, 0, n, AudioTrack.WRITE_BLOCKING);
                    if (bytes <= 0) throw new IOException("audio write: " + bytes);
                    written += bytes / FRAME;

                    if (now - sendLatency >= LATENCY_MS) {
                        sendLatency = now;
                        send(out, MSG_LAT, (int) Math.min(Integer.MAX_VALUE, latencyUs(t)), null);
                    }
                    checkRoute(t, out);

                    long u = t.getUnderrunCount() & 0xffffffffL;
                    if (u != underruns) {
                        underruns = u;
                        if (buffer.underran(now)) resize(t);
                        Log.i(TAG, "audio underrun " + u + ", buffer " + held(t) + " ms");
                        /* 旧音轨的积压不再播：让 guest 清掉，然后按新的容量重新灌满 */
                        send(out, MSG_RESET, 0, null);
                        prime(t, in, out, pcm);
                    } else if (buffer.settle(now)) {
                        resize(t);
                        Log.i(TAG, "audio buffer " + held(t) + " ms");
                    }
                    if (now - lastLog >= 5000) {
                        lastLog = now;
                        Log.i(TAG, "audio latency " + latencyUs(t) + " us, buffer " + held(t) + " ms, underruns " + u
                                + ", routed " + routedType);
                    }
                }
            } catch (IOException e) {
                if (running) Log.i(TAG, "audio: " + e.getMessage() + ", reconnecting");
            } finally {
                track = null;
                if (t != null) try { t.release(); } catch (RuntimeException ignored) { }
                if (s != null) try { s.close(); } catch (IOException ignored) { }
                connection = null;
            }
            try {
                Thread.sleep(1000);
            } catch (InterruptedException e) {
                break;
            }
        }
    }

    /** What the track holds now, in ms: the figure the check's bar is about, read back from the track, not computed. */
    private int held(AudioTrack t) {
        return t.getBufferSizeInFrames() * 1000 / RATE;
    }

    /** 灌满 track 再开播：track 的容量就是可以要的量，所以这一段正好填满它。 */
    private void prime(AudioTrack t, InputStream in, OutputStream out, byte[] pcm) throws IOException {
        send(out, MSG_CREDIT, buffer.periods() * period, null);
        for (int i = 0; i < buffer.periods(); i++) {
            int n = nextPeriod(t, in, pcm);
            if (n < 0) throw new EOFException();
            int bytes = t.write(pcm, 0, n, AudioTrack.WRITE_BLOCKING);
            if (bytes <= 0) throw new IOException("audio write: " + bytes);
            written += bytes / FRAME;
        }
        if (t.getPlayState() != AudioTrack.PLAYSTATE_PLAYING) t.play();
    }

    /** The next period, or -1 at the end of the connection. Control messages in between are handled here. */
    private int nextPeriod(AudioTrack t, InputStream in, byte[] pcm) throws IOException {
        byte[] hdr = new byte[4];
        while (running) {
            int kind = readInt(in, hdr), param = readInt(in, hdr);
            if (kind == MSG_PCM) {
                if (param != period * FRAME) throw new IOException("audio: period " + param);
                readFully(in, pcm, param);
                return param;
            }
            if (kind == MSG_MIC) {
                if (mic != null) mic.want(param != 0);
                continue;
            }
            if (kind == MSG_BYE) return -1;
            /* Unknown kinds carry a length: skip them, an older/newer app must not desynchronise the stream */
            if (param > 0 && param <= 4096) {
                byte[] skip = new byte[param];
                readFully(in, skip, param);
            }
        }
        return -1;
    }
}
