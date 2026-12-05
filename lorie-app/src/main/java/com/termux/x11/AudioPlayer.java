package com.termux.x11;

import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.Build;
import android.util.Log;
import java.io.IOException;
import java.io.InputStream;
import java.net.InetSocketAddress;
import java.net.Socket;

/** 从本机端口取 PCM（48k 16 位立体声）播放。输出设备见 AudioRoute：有系统路由就跟着它，没有才对音轨指定设备。 */
final class AudioPlayer {
    private static final String TAG = "XDesk";
    private static final int RATE = 48000;
    private static final long ROUTE_CHECK_MS = 500;
    private static final int FRAME = 4;
    private static final int BYTES_PER_MS = RATE * FRAME / 1000;
    private static final int CHUNK = 20 * BYTES_PER_MS;
    private static final int MAX_BACKLOG = 80 * BYTES_PER_MS;
    private static final int KEEP_BACKLOG = 20 * BYTES_PER_MS;
    // Keep headroom for decoder startup while starting playback after one 20 ms chunk.
    private static final int TRACK_BUFFER = 60 * BYTES_PER_MS, PREFILL = 20 * BYTES_PER_MS;
    /** The null-sink monitor sends digital silence for as long as the session lasts; stop the track after this. */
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
        thread = new Thread(new Runnable() {
            @Override public void run() { loop(); }
        }, "xdesk-audio");
        thread.start();
    }

    /** Another X server shows now (XServers): its sound from now on. The loop connects again, through it. */
    void reconnect() {
        java.io.Closeable c = connection;
        if (c != null) try { c.close(); } catch (IOException ignored) { }
    }

    void close() {
        running = false;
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
        if (t.getBufferSizeInFrames() > TRACK_BUFFER / FRAME)
            t.setBufferSizeInFrames(TRACK_BUFFER / FRAME);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            t.setStartThresholdInFrames(Math.min(PREFILL / FRAME, t.getBufferSizeInFrames()));
        AudioDeviceInfo want = route.coversSystem() ? null : route.playerDevice();
        reroutes = 0;
        loggedRoute = NO_DEVICE;
        lastRouteCheck = 0;
        preferredId = want != null ? want.getId() : NO_DEVICE;
        t.setPreferredDevice(want);
        return t;
    }

    private static final class Connection implements java.io.Closeable {
        final InputStream in;
        private final java.io.Closeable raw;

        Connection(InputStream in, java.io.Closeable raw) {
            this.in = in;
            this.raw = raw;
        }

        @Override public void close() throws IOException {
            raw.close();
        }
    }

    /** Through the X server, which can reach PulseAudio's private socket. The port is only there with an older xdesk command. */
    private Connection connect() throws IOException {
        if (socket != null) {
            android.net.LocalSocket local = new android.net.LocalSocket();
            try {
                local.connect(new android.net.LocalSocketAddress(socket.getAbsolutePath(),
                        android.net.LocalSocketAddress.Namespace.FILESYSTEM));
                return new Connection(local.getInputStream(), local);
            } catch (IOException e) {
                local.close();
                throw e;
            }
        }
        ICmdEntryInterface x = MainActivity.verifiedServer;
        if (x != null) {
            try {
                android.os.ParcelFileDescriptor fd = x.getAudioConnection();
                if (fd != null) return new Connection(new java.io.FileInputStream(fd.getFileDescriptor()), fd);
            } catch (android.os.RemoteException | RuntimeException e) {
                Log.d(TAG, "audio: " + e);
            }
        }
        Socket s = new Socket();
        try {
            s.setTcpNoDelay(true);
            s.connect(new InetSocketAddress("127.0.0.1", port), 1000);
            return new Connection(s.getInputStream(), s);
        } catch (IOException e) {
            s.close();
            throw e;
        }
    }

    private static boolean isSilent(byte[] b, int off, int len) {
        for (int i = off; i < off + len; i++)
            if (b[i] != 0)
                return false;
        return true;
    }

    /** 这条音轨现在是否因外屏隐私静音；新音轨从有声开始。 */
    private boolean coverQuiet;

    private void loop() {
        byte[] buf = new byte[CHUNK], scratch = new byte[CHUNK];
        while (running) {
            try (Connection c = connect()) {
                connection = c;
                if (!running) break;
                Log.i(TAG, "audio connected");
                InputStream in = c.in;
                AudioTrack t = newTrack();
                track = t;
                coverQuiet = false;
                try {
                    int have = 0, n;
                    int prefill = Math.min(PREFILL, t.getBufferSizeInFrames() * FRAME);
                    int written = 0, underruns = 0;
                    boolean playing = false;
                    long silent = 0, highSince = 0;
                    while (running && (n = in.read(buf, have, buf.length - have)) >= 0) {
                        have += n;
                        int whole = have - have % FRAME;
                        // 积压太多就丢掉，保持声音和画面同步
                        int backlog = in.available();
                        // Pulse hands a client's sound over in bursts as long as that client's latency (300 ms for
                        // paplay and most defaults): a burst is not a backlog. Only one that stays high is dropped.
                        long nowMs = android.os.SystemClock.elapsedRealtime();
                        if (backlog <= MAX_BACKLOG) highSince = 0;
                        else if (highSince == 0) highSince = nowMs;
                        if (backlog > MAX_BACKLOG && nowMs - highSince >= 400) {
                            highSince = 0;
                            long drop = backlog - KEEP_BACKLOG;
                            drop -= drop % FRAME;  // 只丢整数帧，左右声道才不会错位
                            while (drop > 0 && running) {
                                long skipped = in.skip(drop);
                                if (skipped > 0) {
                                    drop -= skipped;
                                    continue;
                                }
                                // 有的流不会 skip：按实际读掉的字节数补齐，否则下一次读从帧中间开始
                                int r = in.read(scratch, 0, (int) Math.min(drop, scratch.length));
                                if (r < 0)
                                    break;
                                drop -= r;
                            }
                        }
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
                                    written = 0;
                                }
                            } else {
                                // 外屏隐私盖着：音量 0，流照常走（SoundCover）
                                boolean quiet = SoundCover.covered();
                                if (quiet != coverQuiet) {
                                    coverQuiet = quiet;
                                    t.setVolume(quiet ? 0f : 1f);
                                }
                                int offset = 0;
                                while (offset < whole && running) {
                                    int count = playing ? whole - offset : Math.min(whole - offset, prefill - written);
                                    int bytes = t.write(buf, offset, count, AudioTrack.WRITE_BLOCKING);
                                    if (bytes <= 0) throw new IOException("audio write: " + bytes);
                                    offset += bytes;
                                    if (!playing) {
                                        written += bytes;
                                        if (written >= prefill) {
                                            t.play();
                                            playing = true;
                                        }
                                    }
                                }
                                if (playing && t.getUnderrunCount() != underruns) {
                                    underruns = t.getUnderrunCount();
                                    Log.i(TAG, "audio underruns: " + underruns);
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
