package io.github.n2ray.xdesk.receiver;

import io.github.n2ray.xdesx.video.VideoWire;
import io.github.n2ray.xdesx.video.AudioLane;
import io.github.rasulnurmamedow.moonlighthost.Moonlight;
import android.os.SystemClock;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.EOFException;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.locks.ReentrantLock;

/** One connection from a phone, see PROTOCOL.md. Its thread reads; a second one sends PINGs and replies. */
final class Session extends Thread implements Video.Listener {
    // WELCOME status
    static final int OK = 0, PAIR = 1, BUSY = 2, VERSION = 3, REFUSED = 4, CHALLENGE = 5;
    private static final int PROTOCOL = 2, NONCE_LENGTH = 64;
    // Message types
    static final int VIDEO_FORMAT = 1, VIDEO_FRAME = 2, AUDIO_FORMAT = 3, AUDIO_DATA = 4, PING = 5, BYE = 6,
            SIZE = 7, KEY_FRAME = 8, CLIPBOARD = 12, INPUT_MODE = 14, IME_AREA = 15, FEATURES = 18, TOUCH_MODE = 35,
            FILE_START = 29, FILE_DATA = 30, FILE_END = 31;
    /** Separate sprites for Mac passthrough and negotiated X desktop cursors. */
    static final int CURSOR_SHAPE = 16, CURSOR_POSITION = 17, MAX_CURSOR = 1 << 20;
    /** SETTINGS (type 19): the phone's input settings as UTF-8 JSON, every field optional (INPUT.md §12). */
    static final int SETTINGS = 19;
    /** Legacy eight-byte formats use HEVC only for passthrough. */
    static final int CODEC_H265 = 0x68323635;
    /** Codecs bit 2, with bit 1: VIDEO_FORMAT may switch to H.265 and back during a stream, and the cursor messages are drawn */
    private static final int PASSTHROUGH = 0x04;
    /** Codecs bit 7: this receiver sends input as the web display does, and takes the clipboard and files. Bit 6 with
     *  it: not a computer, the phone connects here only when chosen and a computer's cable does not take the stream */
    private static final int SENDS_INPUT = 0x80, NOT_COMPUTER = 0x40, MAX_CLIPBOARD = 256 * 1024;
    private static final int MAX_STRING = 1024, MAX_PAYLOAD = 16 << 20;
    private static final byte[] MAGIC = { 'X', 'D', 'S', 'K' };
    // Each is for all of that step, however slowly the bytes come
    private static final int HELLO_TIMEOUT_MS = 10_000;
    // There are no PINGs before OK; this long for the user to type the code
    private static final int CODE_TIMEOUT_MS = 120_000;
    private static final int PING_AFTER_MS = 2_000, LOST_AFTER_MS = 6_000;
    private static final long KEY_FRAME_EVERY_MS = 1_000;

    private final Receiver r;
    private final Socket socket;
    private final String ip;
    // When the handshake step must be done; 0 when streaming
    private volatile long deadline;
    private boolean holdsSlot = true, guessed;
    private boolean pairing;
    private DataInputStream in;
    private OutputStream out;
    private final ReentrantLock writeLock = new ReentrantLock();
    private final LinkedBlockingQueue<byte[]> outbox = new LinkedBlockingQueue<>();
    private volatile long lastSent;
    private volatile boolean streaming, closed;
    private volatile long lastKeyRequest = -KEY_FRAME_EVERY_MS;
    volatile String phoneId = "", phoneName = "";
    // Holds a valid token or has entered the code
    volatile boolean authenticated;
    // Said in WELCOME: this device works the phone
    private volatile boolean control;

    Session(Receiver r, Socket socket, String ip) {
        super("session");
        this.r = r;
        this.socket = socket;
        this.ip = ip;
    }

    /** Sets the socket's timeout to what is left of the deadline before each read. */
    private final class Timed extends FilterInputStream {
        Timed(InputStream in) {
            super(in);
        }

        private void beforeRead() throws IOException {
            long at = deadline;
            if (at == 0) return;
            long left = at - SystemClock.elapsedRealtime();
            if (left <= 0) throw new SocketTimeoutException("handshake took too long");
            socket.setSoTimeout((int) left);
        }

        @Override
        public int read() throws IOException {
            beforeRead();
            return super.read();
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            beforeRead();
            return super.read(b, off, len);
        }
    }

    private void leaveUnpaired() {
        if (holdsSlot) r.leaveUnpaired(ip);
        holdsSlot = false;
    }

    @Override
    public void run() {
        try {
            socket.setTcpNoDelay(true);
            deadline = SystemClock.elapsedRealtime() + HELLO_TIMEOUT_MS;
            in = new DataInputStream(new BufferedInputStream(new Timed(socket.getInputStream()), 1 << 16));
            out = new BufferedOutputStream(socket.getOutputStream(), 1 << 12);
            if (handshake()) stream();
        } catch (IOException e) {
            if (!closed) Log.i(MainActivity.TAG, "connection ended: " + e);
        } finally {
            // Waited for a code and gave none: holds the screen, so it counts as a wrong one. Not if it was closed here
            if (pairing && !guessed && !closed) r.failed(ip);
            closed = true;
            Receiver.closeQuietly(socket);
            leaveUnpaired();
            r.ended(this);
        }
    }

    private boolean handshake() throws IOException {
        byte[] magic = new byte[4];
        in.readFully(magic);
        if (!Arrays.equals(magic, MAGIC)) {
            Log.i(MainActivity.TAG, "not an XDesk phone");
            return false;
        }
        // Answered before reading on: a later version's HELLO may go on differently
        if (in.readUnsignedByte() != PROTOCOL) {
            welcome(VERSION, null);
            return false;
        }
        phoneId = readString();
        phoneName = readString();
        String phoneNonce = readString();
        if (phoneNonce.length() != NONCE_LENGTH) throw new IOException("bad nonce");
        // The phone only answers for the token once this side has shown it has it too
        String receiverId = r.store.id(), nonce = Store.randomHex(NONCE_LENGTH / 2), stored = r.store.token(phoneId);
        challenge(nonce, stored == null ? "" : Store.proof(stored, "receiver", phoneId, receiverId, phoneNonce, nonce));
        String proof = readString();
        authenticated = stored != null && !proof.isEmpty() && MessageDigest.isEqual(
                Store.proof(stored, "phone", phoneId, receiverId, phoneNonce, nonce).getBytes(StandardCharsets.UTF_8),
                proof.getBytes(StandardCharsets.UTF_8));
        if (!authenticated && r.lockedOut(ip)) {
            welcome(REFUSED, null);
            return false;
        }
        if (!r.claim(this)) {
            welcome(BUSY, null);
            return false;
        }
        String newToken = "";
        if (authenticated) {
            leaveUnpaired();
        } else {
            deadline = SystemClock.elapsedRealtime() + CODE_TIMEOUT_MS;
            pairing = true;
            boolean retry = false;
            while (true) {
                if (r.isActive(this)) r.ui.pairing(phoneName, r.pairingCode(), retry);
                welcome(PAIR, null);
                int result = r.checkCode(readString(), ip);
                guessed = true;
                if (result == Receiver.CODE_OK) break;
                if (result == Receiver.CODE_REFUSED) {
                    Log.i(MainActivity.TAG, "too many wrong codes");
                    welcome(REFUSED, null);
                    return false;
                }
                retry = true;
            }
            newToken = r.store.newToken(phoneId);
            authenticated = true;
            leaveUnpaired();
        }
        deadline = 0;
        if (r.isActive(this)) r.ui.connecting(phoneName);
        keys = new VideoWire(newToken.isEmpty() ? stored : newToken, phoneNonce, nonce);
        welcome(OK, newToken);
        streaming = true;
        return true;
    }

    private void challenge(String nonce, String proof) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        DataOutputStream d = new DataOutputStream(b);
        d.writeByte(CHALLENGE);
        writeString(d, r.store.id());
        writeString(d, r.store.name());
        writeString(d, nonce);
        writeString(d, proof);
        write(b.toByteArray());
    }

    private void welcome(int status, String token) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        DataOutputStream d = new DataOutputStream(b);
        d.writeByte(status);
        writeString(d, r.store.id());
        writeString(d, r.store.name());
        if (status == OK) {
            Screen s = r.screen();
            writeString(d, token);
            d.writeShort(s.width);
            d.writeShort(s.height);
            d.writeShort(s.density);
            d.writeShort(s.fps);
            control = r.control;
            d.writeByte(1 | VideoWire.CAP | UdpVideo.CAPABILITY | UdpVideo.PROBE_CAP | (s.hevc ? 2 | PASSTHROUGH : 0) | (control ? SENDS_INPUT | NOT_COMPUTER : 0));
            Log.i(MainActivity.TAG, "streaming from " + phoneName + ", asking for " + s.width + "x" + s.height
                    + " " + s.density + "dpi " + s.fps + "fps" + (s.hevc ? " h265" : "")
                    + (control ? ", with input" : ""));
        }
        write(b.toByteArray());
    }

    private volatile UdpVideo udp;
    private VideoWire keys;
    private volatile VideoWire wire;
    private volatile int epoch;
    private volatile boolean directVideo, canFallback;
    private volatile Audio audio;
    private final Video.Metrics metrics = new Video.Metrics();
    private volatile long lastInteraction;
    private volatile boolean audioRunActive;

    private void status(int id, boolean ok) {
        if (wire != null && !closed && id == epoch)
            outbox.offer(message(VideoWire.STATUS, ByteBuffer.allocate(5).putInt(id).put((byte)(ok ? 1 : 0)).array()));
    }

    @Override public void rendered(int id, long pts, long timeNs) {
        Audio a = audio;
        if (!closed && a != null && id == epoch && a.sync.mode() >= 2) a.sync.rendered(pts, timeNs);
    }

    @Override public boolean clockedAudio() {
        Audio a = audio;
        return a != null && a.sync.mode() >= 2;
    }

    @Override public long presentation(long pts) {
        Audio a = audio;
        long now = System.nanoTime();
        if (wire == null || a == null) return 0;
        return a.sync.deadline(pts, now, lastInteraction);
    }

    @Override public void timing(int id, int elapsedUs, int rendered) {
        if (wire == null || id != epoch || closed) return;
        outbox.offer(message(VideoWire.DIAGNOSTICS, ByteBuffer.allocate(24).putInt(id).putInt(metrics.retries)
                .putInt(metrics.timeouts).putInt(metrics.resets).putInt(metrics.stale).putInt(metrics.authRejects).array()));
        UdpVideo u = udp;
        Audio a = audio;
        if (a != null && (directVideo || a.sync.mode() >= 4) && a.sync.mode() != 0) {
            byte[] report = a.sync.report(id);
            if (audioRunActive) report = ByteBuffer.allocate(36).put(report).putInt(a.sync.holdLimitMs()).array();
            outbox.offer(message(VideoWire.AV_SYNC, report));
        }
        byte[] name = metrics.decoder.getBytes(StandardCharsets.UTF_8);
        int n = Math.min(96, name.length);
        outbox.offer(message(VideoWire.PLAYBACK, ByteBuffer.allocate(28 + n).putInt(id)
                .putInt(metrics.keyWaits).putInt(metrics.lastKeyWaitMs)
                .putInt(a == null ? -1 : a.underruns).putInt(a == null ? 0 : a.droppedBlocks + a.inputDrops.get())
                .putInt(a == null ? 0 : a.writeErrors).putInt(a == null ? 0 : a.bufferMs)
                .put(name, 0, n).array()));
        outbox.offer(message(VideoWire.PIPELINE, ByteBuffer.allocate(32).putInt(id)
                .putInt(metrics.inputTenths).putInt(metrics.renderedTenths).putInt(metrics.pending)
                .putInt(metrics.tailRequests).putInt(metrics.projectorMode)
                .putInt(a == null ? 0 : a.emptyEvents).putInt(a == null ? 0 : a.extraMs).array()));
        outbox.offer(message(VideoWire.TIMING, ByteBuffer.allocate(20).putInt(id).putInt(elapsedUs)
                .putInt(rendered).putInt(u == null ? 0 : u.drops()).putInt(a == null ? 0 : a.backlogMs).array()));
    }

    private boolean receive(Video video, long pts, int flags, byte[] bytes, int size, boolean datagram) {
        long assembled = System.nanoTime();
        if (wire != null) {
            bytes = wire.open(bytes, size, pts, flags);
            if (bytes == null) { metrics.authRejects++; return true; }
            size = bytes.length;
        }
        video.assembledNs = assembled;
        boolean missing = datagram ? video.datagramFrame(pts, flags, bytes, size) : video.frame(pts, flags, bytes, size);
        if (!missing && video.requestCatchUp()) requestKeyFrame(500);
        return missing;
    }

    private int offer;
    private volatile boolean reporting;
    private volatile int activeOffer;

    @Override public int activeOffer() { return activeOffer; }

    @Override public void stats(int id, int fpsTenths, int avgUs, int maxUs) {
        if (!reporting || closed) return;
        byte[] version = BuildConfig.VERSION_NAME.getBytes(StandardCharsets.UTF_8);
        outbox.offer(message(UdpVideo.STATS, ByteBuffer.allocate(16 + version.length)
                .putInt(id).putInt(fpsTenths).putInt(avgUs).putInt(maxUs).put(version).array()));
    }

    private UdpVideo.Feedback feedback(int id) {
        return new UdpVideo.Feedback() {
            public void pathOk() {
                outbox.offer(message(UdpVideo.PATH_OK, ByteBuffer.allocate(4).putInt(id).array()));
            }
            public void report(int reason, int delivered, int repaired, int gaps, int rejected, int skipped) {
                outbox.offer(message(UdpVideo.HEALTH, ByteBuffer.allocate(28).putInt(id).putInt(reason)
                        .putInt(delivered).putInt(repaired).putInt(gaps).putInt(rejected).putInt(skipped).array()));
            }
        };
    }

    private void stopUdp(Video video) {
        if (udp == null) return;
        boolean active = !udp.pending();
        Log.i(MainActivity.TAG, udp.finish());
        activeOffer = 0;
        udp = null;
        if (!active) return;
        video.requireKeyFrame();
        lastKeyRequest = -KEY_FRAME_EVERY_MS;
    }

    private void openUdp(Video video, int id, int port, boolean configured, boolean probe, boolean moon) {
        Runnable fallback = () -> outbox.offer(message(UdpVideo.STOP, ByteBuffer.allocate(4).putInt(id).array()));
        if (!configured || port == 0 || udp != null) {
            fallback.run();
            return;
        }
        long a = Store.RANDOM.nextLong(), b = Store.RANDOM.nextLong();
        try {
            UdpVideo next = new UdpVideo(socket, port, a, b, new RtpVideo.Sink() {
                public boolean frame(long pts, int flags, byte[] bytes, int size) {
                    return receive(video, pts, flags, bytes, size, true);
                }
                public void requestKey() {
                    requestKeyFrame(directVideo ? 250 : 150);
                }
                public boolean recoverDecoder() {
                    return video.recoverDecoder();
                }
            }, fallback, probe ? feedback(id) : null);
            if (moon) next.enableMoonlight();
            udp = next;
        } catch (IOException | RuntimeException | LinkageError e) {
            Log.i(MainActivity.TAG, "UDP unavailable: " + e);
            fallback.run();
            return;
        }
        offer = id;
        if (probe) reporting = true;
        byte[] ready = ByteBuffer.allocate(22).putInt(id).putShort((short) udp.port()).putLong(a).putLong(b).array();
        outbox.offer(message(UdpVideo.READY, ready));
        if (wire != null && probe) udp.allowIdle();
        udp.start();
        Log.i(MainActivity.TAG, moon ? "Moonlight RTP/RS negotiated" : "UDP video negotiated");
    }

    private void stream() throws IOException {
        socket.setSoTimeout(LOST_AFTER_MS);
        boolean moon = r.store.moonlight() && Moonlight.AVAILABLE;
        int options = VideoWire.DIRECT_UDP | VideoWire.DESKTOP_CURSOR | VideoWire.EXTENDED_PROBE;
        DirectAudio source = null;
        long audioRun = 0;
        int cursorX = -1, cursorY = -1;
        options |= VideoWire.MAC_AUDIO_CAP | VideoWire.AUDIO_UDP_CAP | VideoWire.CURSOR_TIME_CAP;
        if (moon) options |= VideoWire.MOONLIGHT | VideoWire.OPUS_CAP;
        outbox.offer(message(VideoWire.OPTIONS, new byte[]{(byte) options}));
        // Preserve the one-byte advertisement for senders before beta.14.
        boolean desktopAudio = moon;
        if (desktopAudio) outbox.offer(message(VideoWire.OPTIONS,
                new byte[]{(byte) options, VideoWire.LINUX_OPUS_CAP}));
        Moonlight.AudioDecoder opus = null;
        byte[] pcm = new byte[Moonlight.PCM_BYTES];
        Thread sender = new Thread(this::sendLoop, "sender");
        sender.start();
        Video video = new Video(r.surface(), this, metrics);
        video.moonlight = moon;
        boolean udpAllowed = false, configured = false;
        byte[] buf = new byte[1 << 18], abuf = new byte[1 << 14];
        try {
            while (!closed) {
                int type = in.readUnsignedByte();
                int len = in.readInt();
                if (len < 0 || len > MAX_PAYLOAD) throw new IOException("payload length " + len);
                switch (type) {
                    case UdpVideo.START:
                        if (len != 4) skip(len);
                        else if (in.readInt() == offer && udp != null && udp.commit()) activeOffer = offer;
                        break;
                    case VideoWire.MOONLIGHT_PROBE:
                    case UdpVideo.PROBE:
                    case UdpVideo.OPEN:
                        if (len == 6) {
                            boolean requested = type == VideoWire.MOONLIGHT_PROBE;
                            openUdp(video, in.readInt(), in.readUnsignedShort(),
                                    configured && (!requested || (moon && wire != null)), type != UdpVideo.OPEN, requested);
                        }
                        else skip(len);
                        break;
                    case UdpVideo.STOP:
                        if (len != 4) skip(len);
                        else if (in.readInt() == offer) stopUdp(video);
                        break;
                    case VIDEO_FORMAT: {
                        if (source != null) { source.close(); source = null; }
                        stopUdp(video);
                        configured = false;
                        need(len, 8);
                        int codec = in.readInt();
                        int w = in.readUnsignedShort(), h = in.readUnsignedShort();
                        if (len == VideoWire.FORMAT_SIZE) {
                            epoch = in.readInt();
                            directVideo = in.readUnsignedByte() == VideoWire.DIRECT;
                            wire = keys;
                            wire.format(codec, w, h, epoch, directVideo);
                            reporting = true;
                        } else {
                            if (wire != null) throw new IOException("unexpected video downgrade");
                            skip(len - 8);
                            directVideo = codec == CODEC_H265;
                        }
                        canFallback = wire != null && (directVideo || codec == CODEC_H265);
                        Log.i(MainActivity.TAG, "video " + Integer.toHexString(codec) + " " + w + "x" + h);
                        if (r.isActive(this)) {
                            r.ui.videoSize(w, h);
                            // Direct Mac streams have a separate cursor, independently of codec.
                            r.ui.cursorPosition(0, 0, false);
                            r.ui.passthrough(directVideo);
                        }
                        video.direct = wire != null && directVideo;
                        video.prepare(codec, w, h, epoch);
                        udpAllowed = wire != null ? (codec == Video.H264 || codec == Video.H265)
                                : !directVideo && codec == Video.H264;
                        lastKeyRequest = -KEY_FRAME_EVERY_MS;
                        break;
                    }
                    case VIDEO_FRAME: {
                        if (udp != null && !udp.pending()) stopUdp(video);
                        need(len, 9);
                        long pts = in.readLong();
                        int flags = in.readUnsignedByte();
                        if ((flags & Video.FLAG_CONFIG) != 0) stopUdp(video);
                        int n = len - 9;
                        if (n > buf.length) buf = new byte[n + n / 4];
                        in.readFully(buf, 0, n);
                        boolean missing = receive(video, pts, flags, buf, n, false);
                        if ((flags & (Video.FLAG_CONFIG | Video.FLAG_KEY)) != 0)
                            configured = udpAllowed && n > 0 && !missing;
                        if (missing) requestKeyFrame(KEY_FRAME_EVERY_MS);
                        break;
                    }
                    case AUDIO_FORMAT: {
                        need(len, 6);
                        int rate = in.readInt(), channels = in.readUnsignedByte(), encoding = in.readUnsignedByte();
                        skip(len - 6);
                        if (source != null) { source.close(); source = null; }
                        if (audio != null) audio.close();
                        if (opus != null) { opus.close(); opus = null; }
                        audio = Audio.create(rate, channels, encoding);
                        break;
                    }
                    case VideoWire.LINUX_AUDIO:
                    case VideoWire.AUDIO_START:
                    case VideoWire.MAC_AUDIO: {
                        boolean desktop = type == VideoWire.LINUX_AUDIO;
                        boolean separate = desktop || type == VideoWire.AUDIO_START;
                        int header = separate ? AudioLane.HEADER : 13;
                        if (wire == null || directVideo == desktop
                                || (desktop ? !desktopAudio : (options & VideoWire.MAC_AUDIO_CAP) == 0)
                                || len <= header || len > header + (desktop ? 1275 : VideoWire.MAX_MAC_AU)) { skip(len); break; }
                        int id = in.readInt();
                        long run = separate ? in.readLong() : 0;
                        int number = separate ? in.readInt() : 0;
                        long startUs = in.readLong();
                        int mapped = in.readUnsignedByte();
                        byte[] au = new byte[len - header];
                        in.readFully(au);
                        if (id != epoch || mapped > 1 || startUs <= 0 || (separate && number <= 0)) break;
                        if (source != null && audioRun != run) { source.close(); source = null; }
                        if (source == null && audio != null && audio.stereo48()) {
                            source = new DirectAudio(audio, desktop);
                            audioRun = run;
                            audioRunActive = separate;
                            if (separate) source.listen(socket, wire, id, run, bytes -> {
                                if (!closed && id == epoch) outbox.offer(message(VideoWire.AUDIO_FEEDBACK, bytes));
                            });
                        }
                        if (source == null || !source.tcp(number, au, startUs, mapped != 0)) {
                            if (source != null) { source.close(); source = null; }
                            if (desktop) desktopAudio = false;
                            else options &= ~VideoWire.MAC_AUDIO_CAP;
                            outbox.offer(message(VideoWire.OPTIONS, desktopAudio
                                    ? new byte[]{(byte) options, VideoWire.LINUX_OPUS_CAP}
                                    : new byte[]{(byte) options}));
                        }
                        break;
                    }
                    case VideoWire.OPUS: {
                        if (source != null) { source.close(); source = null; }
                        if ((options & VideoWire.OPUS_CAP) == 0 || len < 9 || len > 1283) { skip(len); break; }
                        long pts = in.readLong();
                        int bytes = len - 8;
                        in.readFully(abuf, 0, bytes);
                        if (audio == null) break;
                        if (opus == null) opus = new Moonlight.AudioDecoder();
                        if (opus.decodeFrame(abuf, bytes, pcm)) audio.write(pcm, 0, pcm.length, pts);
                        else {
                            desktopAudio = false;
                            options &= ~VideoWire.OPUS_CAP;
                            outbox.offer(message(VideoWire.OPTIONS, new byte[]{(byte) options}));
                        }
                        break;
                    }
                    case AUDIO_DATA: {
                        if (source != null) { source.close(); source = null; }
                        need(len, 8);
                        long audioPts = in.readLong();
                        int n = len - 8;
                        if (n > abuf.length) abuf = new byte[n];
                        in.readFully(abuf, 0, n);
                        if (audio != null) audio.write(abuf, 0, n, audioPts);
                        break;
                    }
                    case CURSOR_SHAPE: {
                        if (len < 9 || len > MAX_CURSOR) {
                            skip(len);
                            break;
                        }
                        float cw = in.readUnsignedShort() / 65535f, ch = in.readUnsignedShort() / 65535f;
                        float hx = in.readUnsignedShort() / 65535f, hy = in.readUnsignedShort() / 65535f;
                        byte[] png = new byte[len - 8];
                        in.readFully(png);
                        android.graphics.Bitmap shape = null;
                        try {
                            shape = android.graphics.BitmapFactory.decodeByteArray(png, 0, png.length);
                        } catch (RuntimeException ignored) { }
                        if (shape != null && r.isActive(this)) r.ui.cursorShape(shape, cw, ch, hx, hy);
                        break;
                    }
                    case VideoWire.CURSOR_TIME:
                    case CURSOR_POSITION: {
                        boolean timed = type == VideoWire.CURSOR_TIME;
                        if (len != (timed ? 17 : 5)) {
                            skip(len);
                            break;
                        }
                        int x = in.readUnsignedShort(), y = in.readUnsignedShort();
                        float cx = x / 65535f, cy = y / 65535f;
                        boolean shown = in.readUnsignedByte() != 0;
                        long arrived = System.nanoTime();
                        Runnable applied = null;
                        if (timed) {
                            int id = in.readInt();
                            long queued = in.readLong();
                            if (id != epoch || !directVideo || wire == null) break;
                            applied = () -> {
                                long uiUs = (System.nanoTime() - arrived) / 1000;
                                if (!closed && epoch == id && uiUs <= 2_000_000)
                                    outbox.offer(message(VideoWire.CURSOR_ACK, ByteBuffer.allocate(16)
                                            .putInt(id).putLong(queued).putInt((int)uiUs).array()));
                            };
                        }
                        if (!directVideo && shown && (x != cursorX || y != cursorY)) lastInteraction = arrived;
                        cursorX = x;
                        cursorY = y;
                        if (r.isActive(this)) r.ui.cursorPosition(cx, cy, shown, applied);
                        break;
                    }
                    case SETTINGS: {
                        // INPUT.md §12: the phone's settings, every field optional. The JSON is tiny
                        if (len > MAX_STRING) {
                            skip(len);
                            break;
                        }
                        byte[] b = new byte[len];
                        in.readFully(b);
                        if (control && r.isActive(this)) {
                            try {
                                org.json.JSONObject j = new org.json.JSONObject(new String(b, StandardCharsets.UTF_8));
                                float pointer = (float) j.optDouble("pointerSpeed", 1);
                                float scroll = (float) j.optDouble("scrollSpeed", 1);
                                r.ui.settings(pointer, scroll, j.optBoolean("naturalScroll", false));
                            } catch (org.json.JSONException e) {
                                Log.i(MainActivity.TAG, "settings: " + e);
                            }
                        }
                        break;
                    }
                    case IME_AREA: {
                        if (len != 2) {
                            skip(len);
                            break;
                        }
                        int area = in.readUnsignedShort();
                        if (control && r.isActive(this)) r.ui.imeArea(area);
                        break;
                    }
                    case INPUT_MODE: {
                        if (len != 1) {
                            skip(len);
                            break;
                        }
                        int mode = in.readUnsignedByte();
                        if (control && r.isActive(this)) r.ui.inputMode(mode);
                        break;
                    }
                    case TOUCH_MODE: {
                        // The phone could not switch the app in front (PROTOCOL.md TOUCH_MODE)
                        skip(len);
                        if (control && r.isActive(this)) r.ui.touchModeRefused();
                        break;
                    }
                    case FEATURES: {
                        if (len < 4) {
                            skip(len);
                            break;
                        }
                        int bits = in.readInt();
                        skip(len - 4);
                        if (control && r.isActive(this)) r.ui.features(bits);
                        break;
                    }
                    case CLIPBOARD: {
                        if (len > MAX_CLIPBOARD) {
                            skip(len);
                            break;
                        }
                        byte[] b = new byte[len];
                        in.readFully(b);
                        if (control && r.isActive(this))
                            r.ui.clipboard(new String(b, StandardCharsets.UTF_8));
                        break;
                    }
                    case FILE_START: {
                        if (len > MAX_STRING) throw new IOException("file name length " + len);
                        byte[] b = new byte[len];
                        in.readFully(b);
                        if (control) files().start(new String(b, StandardCharsets.UTF_8));
                        break;
                    }
                    case FILE_DATA: {
                        if (len > buf.length) buf = new byte[len];
                        in.readFully(buf, 0, len);
                        if (control) files().data(buf, len);
                        break;
                    }
                    case FILE_END:
                        skip(len);
                        if (control) files().end();
                        break;
                    case BYE:
                        Log.i(MainActivity.TAG, "phone stopped");
                        return;
                    default:
                        // PING, and types a later version may add
                        skip(len);
                }
            }
        } finally {
            closed = true;
            sender.interrupt();
            stopUdp(video);
            video.release();
            if (source != null) source.close();
            if (opus != null) opus.close();
            if (audio != null) audio.close();
            if (control) files().drop();
        }
    }

    private Downloads files() {
        return r.downloads;
    }

    /** Input for the phone, in order, from any thread. Nothing before the stream or from a receiver that did not say it sends input. */
    void send(int type, byte[] payload) {
        if (!control || !streaming || closed) return;
        if (type >= 20 && type <= 26 || type == 33 || type == 34) lastInteraction = System.nanoTime();
        outbox.offer(message(type, payload));
    }

    @Override public void refreshTail(int id) {
        if (!closed && directVideo && id == epoch && wire != null) requestKeyFrame(500);
    }

    private synchronized void requestKeyFrame(long interval) {
        long now = SystemClock.elapsedRealtime();
        if (now - lastKeyRequest < interval) return;
        lastKeyRequest = now;
        outbox.offer(message(KEY_FRAME, new byte[0]));
    }

    void sendSize(Screen s) {
        if (!streaming || closed) return;
        byte[] p = new byte[6];
        p[0] = (byte) (s.width >> 8);
        p[1] = (byte) s.width;
        p[2] = (byte) (s.height >> 8);
        p[3] = (byte) s.height;
        p[4] = (byte) (s.density >> 8);
        p[5] = (byte) s.density;
        Log.i(MainActivity.TAG, "screen now " + s.width + "x" + s.height + " " + s.density + "dpi");
        outbox.offer(message(SIZE, p));
    }

    private void sendLoop() {
        byte[] ping = message(PING, new byte[0]);
        try {
            while (!closed) {
                byte[] m = outbox.poll(500, TimeUnit.MILLISECONDS);
                if (m != null) write(m);
                else if (SystemClock.elapsedRealtime() - lastSent >= PING_AFTER_MS) write(ping);
            }
        } catch (InterruptedException e) {
            // Session over
        } catch (IOException e) {
            if (!closed) Log.i(MainActivity.TAG, "send: " + e);
            Receiver.closeQuietly(socket);
        }
    }

    /** Ends the session from another thread; BYE first when the user closed the receiver during a stream */
    void kill(boolean bye) {
        closed = true;
        if (bye && streaming) {
            try {
                if (writeLock.tryLock(300, TimeUnit.MILLISECONDS)) {
                    try {
                        out.write(message(BYE, new byte[0]));
                        out.flush();
                    } finally {
                        writeLock.unlock();
                    }
                }
            } catch (IOException | InterruptedException e) {
                // Closing anyway
            }
        }
        Receiver.closeQuietly(socket);
    }

    @Override
    public void firstFrame(int id) {
        status(id, true);
        if (!closed && r.isActive(this)) r.ui.streaming();
    }

    @Override
    public void cannotDecode(int width, int height) {
        if (canFallback) status(epoch, false);
        else if (r.isActive(this)) r.ui.cannotDecode(phoneName, width, height);
    }

    private void write(byte[] b) throws IOException {
        writeLock.lock();
        try {
            out.write(b);
            out.flush();
            lastSent = SystemClock.elapsedRealtime();
        } finally {
            writeLock.unlock();
        }
    }

    private static byte[] message(int type, byte[] payload) {
        byte[] m = new byte[5 + payload.length];
        m[0] = (byte) type;
        m[1] = (byte) (payload.length >>> 24);
        m[2] = (byte) (payload.length >>> 16);
        m[3] = (byte) (payload.length >>> 8);
        m[4] = (byte) payload.length;
        System.arraycopy(payload, 0, m, 5, payload.length);
        return m;
    }

    private String readString() throws IOException {
        int len = in.readUnsignedShort();
        if (len > MAX_STRING) throw new IOException("string length " + len);
        byte[] b = new byte[len];
        in.readFully(b);
        return new String(b, StandardCharsets.UTF_8);
    }

    private static void writeString(DataOutputStream d, String s) throws IOException {
        byte[] b = s.getBytes(StandardCharsets.UTF_8);
        // Only a name could be this long; cut it on a character boundary
        while (b.length > MAX_STRING) {
            s = s.substring(0, s.length() - 1);
            b = s.getBytes(StandardCharsets.UTF_8);
        }
        d.writeShort(b.length);
        d.write(b);
    }

    private static void need(int len, int min) throws IOException {
        if (len < min) throw new IOException("payload too short: " + len);
    }

    private void skip(int n) throws IOException {
        while (n > 0) {
            int k = in.skipBytes(n);
            if (k <= 0) {
                if (in.read() < 0) throw new EOFException();
                k = 1;
            }
            n -= k;
        }
    }
}
