package com.termux.x11;

import io.github.n2ray.xdesx.video.VideoWire;
import io.github.n2ray.xdesx.video.AudioLane;
import io.github.n2ray.xdesx.webrtc.WebRtcVideo;
import io.github.rasulnurmamedow.moonlighthost.Moonlight;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Log;
import android.view.Display;
import android.view.Surface;
import com.termux.x11.app.R;
import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * Streams a display to xdesx Receiver on another device, see receiver/PROTOCOL.md. The display is made by an injector
 * of its own (public and trusted, like AppDisplay), so xdesx uses it like a cable-connected external display: desktop,
 * Android apps, cursor, dashboard and density all work as there, TargetDisplay counts it as real. Its picture goes into
 * a hardware H.264 encoder. Sound is the phone's whole output, recorded by that injector (OutputCapture), so nothing
 * plays on the phone meanwhile; or, by the sound output setting (updateSound), it stays on the phone, e.g. in headphones.
 *
 * If that injector dies (Shizuku killed, the built-in server restarted), the connection to the receiver stays and a new
 * injector makes a new display, a few times. Apps on the old display go to the phone as from an unplugged display.
 */
final class WirelessDisplay {
    interface Listener {
        /** Connecting, streaming or stopped. Main thread. */
        void onWirelessChanged();
        /** The display is there (again). Main thread. */
        void onWirelessDisplay(int displayId);
        /** The receiver shows a code. Call reply.answer with what the user typed, or with null to give up. Main thread. */
        void onWirelessPairing(String receiverName, boolean wrongBefore, Pairing reply);
        void onWirelessMessage(String message);
    }

    interface Pairing {
        void answer(String code);
    }

    private static final String TAG = "XdesxWireless";
    static final int PORT = 47140;
    static final String SERVICE_TYPE = "_xdesk-display._tcp";
    private static final byte[] MAGIC = {'X', 'D', 'S', 'K'};
    private static final int VERSION = 2;
    private static final int OK = 0, PAIR = 1, BUSY = 2, BAD_VERSION = 3, REFUSED = 4, CHALLENGE = 5;
    private static final int VIDEO_FORMAT = 1, VIDEO_FRAME = 2, AUDIO_FORMAT = 3, AUDIO_DATA = 4, PING = 5, BYE = 6,
        SIZE = 7, KEY_FRAME = 8, ADDRESSES = 11, CLIPBOARD = 12;
    /** FEATURES (18): what this phone understands, sent right after the session starts. SETTINGS (19) is its JSON
     *  sibling, sent after it and on every change. */
    private static final int FEATURES = 18, SETTINGS = 19;
    /** FEATURES bits: 0 the ANDROID (27) actions 4 and 5; 1 a Mac keyboard, KEYBOARD (32); 2 SETTINGS (19);
     *  3 this phone says whether the picture contains a cursor (INPUT_MODE 3), and expects the receiver to hide
     *  its own pointer when it does; 4 SCROLL_FINE (33); 5 TOUCH (34); 6 TOUCH_MODE (35): one 像电脑 / 像平板 per app for
     *  the phone and the receiver, switched from either. */
    private static final int FEATURE_ACTIONS = 1, FEATURE_RAW_COMMAND = 2, FEATURE_SETTINGS = 4,
            FEATURE_PICTURE_CURSOR = 8, FEATURE_SCROLL_FINE = 16, FEATURE_TOUCH = 32, FEATURE_TOUCH_MODE = 64;
    /** Browser → phone only (web display): relative mouse, buttons, wheel steps, Linux key codes, typed text. */
    /** Web only, for ?debug: the browser's 8 bytes come back followed by this phone's clock, in the frames' microseconds. */
    private static final int TIME = 9;
    /** Web only: u8 1 when the phone's touchpad took the pointer, so that the page hides the computer's. */
    private static final int POINTER = 10;
    private static final int CODECS_SENDS_INPUT = 0x80;
    /** With bit 7: a tablet or phone running xdesx Receiver, not a computer. Connected to only when chosen. */
    private static final int CODECS_NOT_COMPUTER = 0x40;
    private static final int IN_MOVE = 20, IN_BUTTON = 21, IN_SCROLL = 22, IN_KEY = 23, IN_TEXT = 24, IN_ABS = 25, IN_LAYOUT = 26, IN_SCROLL_FINE = 33, IN_TOUCH = 34, IN_TOUCH_MODE = 35,
        IN_ANDROID = 27, IN_CHOOSE = 28, FILE_START = 29, FILE_DATA = 30, FILE_END = 31, APPS = 13, INPUT_MODE = 14;
    /** Receiver → phone (a Mac receiver): u8 the kind of its keyboard. Sent once per connection, with FEATURES bit 1. */
    private static final int KEYBOARD = 32;
    /** KEYBOARD kinds: a Mac keyboard, whose Command arrives as KEY_LEFTMETA/RIGHTMETA (125/126), untranslated. */
    static final int KEYBOARD_MAC = 1;
    /** Phone → xdesx Receiver: u16 where the input method begins, 0 to 65535 down the picture; 65535 while it is not showing. */
    private static final int IME_AREA = 15;
    private static final int IME_NONE = 0xFFFF;
    /** After a tap: when to look whether it opened the input method; while it shows, how often to look whether it went.
     *  The looks are wider apart than InjectorService's dumpsys cache, so that a later one really reads the windows. */
    private static final long[] IME_CHECKS_MS = {300, 2900};
    private static final long IME_WATCH_MS = 1000;
    private static final int CODEC_H264 = 0x68323634;
    private static final long PING_AFTER_MS = 2000;
    private static final String LOOPBACK = "127.0.0.1";
    private static final int CLIPBOARD_POLL_MS = 500, MAX_CLIPBOARD = 256 * 1024;
    private static final int RECONNECT_PAUSE_MS = 300, RECONNECT_CONNECT_MS = 1500;
    private static final int TIMEOUT_MS = 6000, CONNECT_MS = 5000, PAIRING_MS = 120000, INJECTOR_MS = 15000;
    private static final long BYE_WAIT_MS = 1500;
    private static final int MAX_PAYLOAD = 16 << 20;
    /** New injectors after one died, before giving up. */
    private static final int MAX_INJECTOR_RETRIES = 3;
    /** Pixels per second at 1920x1080 and 60 fps; text on a desktop needs a fair rate. */
    private static final int BITRATE_1080P = 12_000_000, MIN_BITRATE = 4_000_000, WIRED_FPS = 120;
    /** A browser shows the picture pixel for pixel, so text needs more. The network decides what is left of it (adjustBitrate). */
    private static final int BITRATE_1080P_WEB = 20_000_000;
    private static final int CALM_SECONDS_TO_RISE = 4;
    /** Over a network the bit rate follows how much of each second went into waiting for the socket. */
    private volatile int fullBitrate, currentBitrate, calmSeconds;
    private volatile boolean receiverBehind;
    private final java.util.concurrent.atomic.AtomicLong writeNanos = new java.util.concurrent.atomic.AtomicLong();

    static final int IDLE = 0, CONNECTING = 1, STREAMING = 2;

    private static volatile WirelessDisplay instance;
    /** For TargetDisplay, which asks from anywhere. */
    private static volatile int displayId = Display.INVALID_DISPLAY;

    private final Context context;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final SharedPreferences prefs;
    private Listener listener;
    private boolean displayOnly;
    void useAsDesktopOutput(){displayOnly=true;}
    /** What a receiver or browser sends is ignored: the desktop is worked from the phone. */
    /** The browser with the stream may work the desktop, as the user allowed on the phone. */
    private volatile boolean webControl;
    // A native receiver may return only finger frames, and only for this explicitly approved connection.
    private static final int FEATURE_DESKTOP_TOUCH=128;
    private volatile Socket touchSocket;
    private volatile int touchGeneration;

    boolean offersReceiverTouch() {
        int mask=CODECS_SENDS_INPUT | CODECS_NOT_COMPUTER;
        return displayOnly && !web && !webLost && running && state==STREAMING && receiverId!=null &&
                socket!=null && (receiverCodecs & mask)==mask;
    }
    boolean receiverTouch() { return touchSocket!=null && touchSocket==socket && !web; }

    void setReceiverTouch(boolean on) {
        Socket peer=socket;
        if (!offersReceiverTouch() || peer==null || on==receiverTouch()) return;
        touchGeneration++;
        touchSocket=on?peer:null;
        releaseWebInput(false);
        if (webInput!=null) webInput.touchMode(true);
        pointerWriter.execute(() -> {
            synchronized (writeLock) {
                if (peer!=socket || web || on!=receiverTouch()) return;
                try { desktopFeatures(); }
                catch (IOException e) { Log.w(TAG,"Sending receiver touch mode failed",e); }
            }
        });
    }

    private void desktopFeatures() throws IOException {
        int bits=FEATURE_PICTURE_CURSOR | (receiverTouch()?FEATURE_DESKTOP_TOUCH:0);
        writeMessage(FEATURES,ByteBuffer.allocate(4).putInt(bits).array(),0,4);
    }

    private android.content.SharedPreferences webBrowsers() {
        return context.getSharedPreferences("xdesx-web-control", Context.MODE_PRIVATE);
    }
    /** By the page's own random id, which only that browser and this phone know. */
    boolean webAllowed(String id) {
        return !displayOnly || webBrowsers().getBoolean(id, false);
    }
    boolean webControl() {
        return web && webControl;
    }
    /** Main thread. Kept for this browser's next visits. */
    void setWebControl(boolean on) {
        String id = webClient;
        if (!web || id == null) return;
        if (on) webBrowsers().edit().putBoolean(id, true).apply();
        else webBrowsers().edit().remove(id).apply();
        webControl = on;
        // Behind what is already on its way to the desktop
        if (!on) ui.post(this::releaseWebInput);
        pointerWriter.execute(() -> {
            synchronized (writeLock) {
                if (webSocket == null || webLost || !id.equals(webClient)) return;
                try {
                    webSocket.sendText("{\"status\":\"control\",\"view\":" + !on + "}");
                    if (on) sendWebFullscreen();
                } catch (IOException e) {
                    Log.i(TAG, "web control: " + e);
                }
            }
        });
    }
    /** What a browser may send to the desktop, see webInput(). */
    private static boolean webInputType(int type) {
        return type >= IN_MOVE && type <= IN_ABS || type == IN_ANDROID || type == IN_SCROLL_FINE || type == IN_TOUCH
                || type == IN_TOUCH_MODE;
    }

    private volatile int state = IDLE;
    private volatile String receiverName, address;
    private volatile boolean running, keyFrameWanted, soundCaptured, web;
    /** The receiver sends a keyboard and mouse as a browser does: xdesx for a computer. Said by bit 7 of its codecs. */
    private volatile boolean inputReceiver;
    /** An input receiver that is a computer: connected to again by itself, and a cable to it may move the stream there. */
    private volatile boolean computer;
    /** KEYBOARD kind the receiver said this session, 0 until it does: KEYBOARD_MAC for a Mac keyboard. */
    private volatile int keyboardKind;
    /** A new picture size the receiver asked for, taken up by the stream. */
    private volatile int[] resizeTo;
    /** Where a computer can be reached besides the address in use, and where it asked to be reached next. */
    private volatile String[] receiverAddresses = new String[0];
    private volatile String preferHost;
    private volatile int receiverPort;
    /** The injector of the display being streamed, and its sound recording (null while the sound stays on the phone). */
    private volatile IInjector injector;
    private volatile ParcelFileDescriptor soundPipe, formattedSound;
    private volatile boolean linuxCap;
    private volatile DesktopSound desktopSound;

    static LinuxPcm linuxPcm() {
        WirelessDisplay d = instance;
        DesktopSound route = d == null ? null : d.desktopSound;
        return route != null && route.active() ? route.pcm : null;
    }

    private boolean forwardingSound() {
        MacPass pass = macPass;
        return pass != null && pass.directSound();
    }
    private final Object soundLock = new Object();
    private volatile Socket socket;
    private volatile WebSocket webSocket;
    /** The browser has been told that the phone's touchpad has the pointer. */
    private volatile boolean phonePointer;
    /**
     * A browser's connection is gone (a reload, a network hiccup) but the session goes on for GRACE_MS: frames are dropped,
     * the display and the apps on it stay, and the same browser takes up where it was (resumeWeb). Under writeLock.
     */
    private volatile boolean webLost;
    private volatile long graceUntil;
    private volatile String webClient;
    private volatile int streamWidth, streamHeight;
    /** The encoder's codec config: it comes once, and a browser that returns needs it. */
    private volatile byte[] lastConfig;
    private static final long GRACE_MS = 8000;
    /** DISPLAY.md §5.4: a receiver that drops keeps its display and what is on it this long, the encoder paused. */
    private static final long RECEIVER_GRACE_MS = 60_000;
    /**
     * The screen as ScreenProfiles knows it, and its own density for the picture it is sent (160 = 1×, 0 unknown),
     * DISPLAY.md §4.1, §5.2. handshakeId is what the last handshake said, before it is taken as the session's.
     */
    private volatile String receiverId, handshakeId;
    private volatile int receiverDensity;
    private volatile InputSink webInput;
    /** Why the stream ended for good, for a browser (see finalMessage); null for a lost connection. */
    private volatile String endReason;
    /** Key frames at most once a second: a browser behind asks with every frame, and IDR frames make it worse. */
    private volatile long lastSyncRequest;
    private volatile UdpSender udp;
    private VideoPump videoPump; // Owned by writeLock, one per active UDP offer.
    private int udpOffer;
    private boolean udpDisabled, tcpNeedsKey;
    private final UdpSender.Profile moonlightProfile = new UdpSender.Profile();
    private final UdpSender.Retry retry = new UdpSender.Retry();
    private volatile int receiverFps = 60;
    private int encoderFps;
    private volatile VideoWire videoWire;
    private volatile int desktopCodec = CODEC_H264;
    private volatile boolean avcOnly, restartEncoder;
    /**
     * When the picture that a new connection waits for must have left, 0 for none. The encoder makes a key frame only from
     * a new picture, and a desktop on which nothing moves has none: the page stayed black until something did.
     */
    private volatile long pictureDueAt;
    private static final long PICTURE_WAIT_MS = 400;
    /** The browser decodes HEVC with WebCodecs. */
    private volatile boolean webHevc;
    /**
     * The same video over UDP to a browser that takes WebRTC. The stream starts over the WebSocket and moves with a key
     * frame once the connection stands, and back when it fails. One try per connection. Under writeLock.
     */
    private WebRtcVideo rtc;
    private boolean rtcWanted, rtcOpen, rtcLive, rtcHevc;
    private volatile int videoEpoch, receiverOptions;
    private int slowWindows;
    // Owned by writeLock. Count completed writes, including the TCP handoff.
    private int submittedPictures, udpPictures, tcpPictures;
    private long rateStartMs, sendPeakNs;
    private long firstOutputDeadline, formatStartedMs;

    private boolean advancedVideo() { return !web && videoWire != null; }

    private void videoFormat(int codec, int width, int height, boolean direct) throws IOException {
        closeDesktopSound();
        decoderStalled = false;
        formatStartedMs = rateStartMs = SystemClock.uptimeMillis();
        submittedPictures = udpPictures = tcpPictures = 0;
        sendPeakNs = 0;
        byte[] format = advancedVideo() ? videoWire.format(codec, width, height, ++videoEpoch, direct)
                : ByteBuffer.allocate(8).putInt(codec).putShort((short) width).putShort((short) height).array();
        firstOutputDeadline = 0;
        slowWindows = 0;
        writeMessage(VIDEO_FORMAT, format, 0, format.length);
        Log.i(TAG, "video #" + videoEpoch + (direct ? " Mac direct " : " desktop ")
                + (codec == CODEC_H265 ? "HEVC " : "AVC ") + width + "x" + height + " sealed=" + advancedVideo());
    }

    private ByteBuffer videoPayload(ByteBuffer data, long pts, int flags) throws IOException {
        if (!advancedVideo()) return data;
        return videoWire.seal(data, pts, flags);
    }

    private void tcpFrame(byte[] head, ByteBuffer data) throws IOException {
        ByteBuffer payload = videoPayload(data, ByteBuffer.wrap(head).getLong(), head[8]);
        writeMessage(VIDEO_FRAME, head, payload, payload.remaining());
    }

    private void outputStatus(int id, boolean ok) {
        if (!advancedVideo() || id != videoEpoch || (ok && firstOutputDeadline < 0)) return;
        Log.i(TAG, "receiver #" + id + (macPass == null ? " desktop" : " Mac direct") +
                (ok ? " first output" : " output failed") + " handoff_ms=" +
                (SystemClock.uptimeMillis() - formatStartedMs));
        firstOutputDeadline = ok ? -1 : 0;
        MacPass p = macPass;
        if (p != null) {
            if (!ok) p.dead = true;
            else if (p.formatSent && p.keySent) p.confirmed = true;
        } else if (!ok && desktopCodec == CODEC_H265 && !avcOnly) {
            avcOnly = true;
            resizeTo = new int[]{streamWidth, streamHeight};
            Log.w(TAG, "HEVC decoder unavailable, restarting in AVC");
        }
    }

    private DataOutputStream out;
    private final Object writeLock = new Object();
    // Shared by encoder output buffers under writeLock. Audio and Mac passthrough already have byte arrays.
    private byte[] videoScratch;
    private volatile long lastWrite;
    private final LinkedBlockingQueue<String> codes = new LinkedBlockingQueue<>();
    private volatile Thread worker;
    /** A start() waiting for the previous session to end; stop() or a newer start() replaces it. */
    private volatile Thread starting;
    private Thread byeThread;

    static synchronized WirelessDisplay get(Context c) {
        if (instance == null) instance = new WirelessDisplay(c.getApplicationContext());
        return instance;
    }

    private WirelessDisplay(Context c) {
        context = c;
        prefs = c.getSharedPreferences("wireless", Context.MODE_PRIVATE);
    }

    /** The display being streamed, or INVALID_DISPLAY. */
    static int displayId() {
        return displayId;
    }

    // A recorder gets only this desktop encoder's frames, never a mirror of the phone.
    private volatile CaptureQueue<MediaFormat> captureMovie, captureStill;

    boolean captureReady(int id) {
        return id > 0 && id == displayId && displayOnly && state == STREAMING && running &&
                !web && !webLost && macPass == null && !restartEncoder && resizeTo == null;
    }

    boolean captureSoundReady(int id) {
        return captureReady(id) && soundCaptured && soundPipe != null && soundPipe == formattedSound;
    }

    synchronized boolean capture(int id, CaptureQueue<MediaFormat> queue, boolean still, boolean sound) {
        if (!captureReady(id) || (still ? captureStill : captureMovie) != null) return false;
        if (sound) {
            ParcelFileDescriptor route = soundPipe;
            if (still || route == null || route != formattedSound || !soundCaptured) return false;
            queue.withSound(route);
        }
        if (still) captureStill = queue;
        else captureMovie = queue;
        keyFrameWanted = true;
        return true;
    }

    synchronized void releaseCapture(CaptureQueue<MediaFormat> queue) {
        if (captureStill == queue) captureStill = null;
        if (captureMovie == queue) captureMovie = null;
        queue.close();
    }

    private synchronized void endCaptureSound(ParcelFileDescriptor route) {
        if (captureMovie != null) captureMovie.soundEnded(route);
    }

    private synchronized void endCapture() {
        if (captureStill != null) releaseCapture(captureStill);
        if (captureMovie != null) releaseCapture(captureMovie);
    }

    private void captureFrame(MediaCodec encoder, ByteBuffer data, long timeUs, boolean key) {
        CaptureQueue<MediaFormat> movie = captureMovie, still = captureStill;
        if (movie == null && (!key || still == null)) return;
        try {
            MediaFormat format = key ? encoder.getOutputFormat() : null;
            if (movie != null && !movie.offer(data, timeUs, key, format)) releaseCapture(movie);
            if (key && still != null) {
                still.offer(data, timeUs, true, format);
                releaseCapture(still);
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "Capture ended", e);
            endCapture();
        }
    }

    void setListener(Listener l) {
        listener = l;
    }

    int state() {
        return state;
    }

    boolean isActive() {
        return state != IDLE;
    }

    /** Whether the phone's sound goes to the receiver. */
    boolean capturesSound() {
        return soundCaptured;
    }

    /**
     * The same sound output setting as for a cable (AudioRoute): system default follows the display, here the receiver;
     * an output of the phone that is there (headphones, the speaker...) keeps the sound on the phone.
     */
    private boolean soundToReceiver() {
        return !AudioRoute.get(context).choosesPresentOutput();
    }

    /** After the choice or the phone's outputs changed. Also while streaming: the recording starts or stops. */
    void updateSound() {
        if (injector == null) return;
        // captureOutput is a Binder call that starts a recording, not for the main thread
        new Thread(() -> {
            synchronized (soundLock) {
                IInjector i = injector;
                if (i == null || state != STREAMING) return;
                boolean on = soundToReceiver();
                if (on && soundPipe == null) captureSound(i);
                else if (!on && soundPipe != null) stopSound();
            }
        }, "xdesk-wireless-sound-switch").start();
    }

    String receiverName() {
        return receiverName;
    }

    /** The address typed last, for the address field. */
    String lastAddress() {
        return prefs.getString("last_address", "");
    }

    /**
     * Main thread. Stops a running stream first.
     *
     * @param name and id as the receiver announces them, null for an address the user typed
     */
    /**
     * Main thread. Also while streaming to another receiver: the state of one session (socket, output, display) is
     * shared, so the new one only begins once the old one has ended.
     */
    void start(final String host, final int port, final String name) {
        start(host, port, name, false);
    }

    /**
     * @param auto an automatic reconnection (the computer used last showed up again): only a receiver that proves it
     *     holds the saved token is taken, and no pairing is started from it. A network can announce any id.
     */
    void start(final String host, final int port, final String name, final boolean auto) {
        stop();
        final Thread previous = worker, bye = byeThread;
        final Socket oldSocket = socket;
        if (name == null) prefs.edit().putString("last_address", host).apply();
        final String shownName = name != null ? name : host;
        receiverName = shownName;
        setState(CONNECTING);
        context.startForegroundService(new Intent(context, DesktopService.class)
            .putExtra(DesktopService.EXTRA_TITLE, context.getString(R.string.xd_wireless_title, shownName)));
        Thread t = new Thread(() -> {
            finish(previous, bye, oldSocket);
            if (starting != Thread.currentThread()) {
                // stop() came first; a newer start() has its own state
                if (starting == null && !running) setState(IDLE);
                return;
            }
            starting = null;
            address = host;
            receiverPort = port;
            web = false;
            inputReceiver = false;
            computer = false;
            keyboardKind = 0;
            resizeTo = null;
            receiverId = null;
            receiverDensity = 0;
            endReason = null;
            receiverName = shownName;
            codes.clear();
            running = true;
            run(host, port, auto);
        }, "xdesk-wireless");
        starting = t;
        worker = t;
        t.start();
    }

    /** Waits for an ended session's threads. Its BYE may hang on a dead network, so the socket gets closed after a while. */
    private static void finish(Thread previous, Thread bye, Socket socket) {
        try {
            if (bye != null) bye.join(BYE_WAIT_MS);
            closeQuietly(socket);
            if (previous != null) previous.join();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    /** Main thread. */
    void stop() {
        starting = null;
        if (!running) return;
        running = false;
        codes.offer("");
        final Socket s = socket;
        final WebSocket w = webSocket;
        // Off the main thread: a write may block on a slow network
        byeThread = new Thread(() -> {
            try {
                writeMessage(BYE, new byte[0], 0, 0);
            } catch (IOException ignored) { }
            if (w != null) w.close();
            closeQuietly(s);
        }, "xdesk-wireless-bye");
        byeThread.start();
    }

    private void setState(final int s) {
        state = s;
        if (s != STREAMING) placedAbsolutely(false);
        ui.post(() -> {
            if (listener != null) listener.onWirelessChanged();
            if (s == IDLE) DesktopService.stopIfIdle(context);
        });
    }

    private void message(final int id, final Object... args) {
        ui.post(() -> {
            if (listener != null) listener.onWirelessMessage(context.getString(id, args));
        });
    }

    /**
     * A message for an ending that trying again would not help (no injector, no display): a browser is told so and
     * stops reconnecting, rather than starting the same failure again every few seconds.
     */
    private void finalMessage(final int id, final Object... args) {
        endReason = context.getString(id, args);
        message(id, args);
    }

    // --- 连接和配对 ---

    private void run(String host, int port, boolean requireProof) {
        Socket s = new Socket();
        try {
            socket = s;
            s.setTcpNoDelay(true);
            s.connect(new InetSocketAddress(host, port), CONNECT_MS);
            DataInputStream in = new DataInputStream(new BufferedInputStream(s.getInputStream(), 1 << 16));
            out = new DataOutputStream(new BufferedOutputStream(s.getOutputStream(), 1 << 16));
            // While pairing nothing is read, so this only limits a receiver that does not answer
            s.setSoTimeout(TIMEOUT_MS);
            int[] size = handshake(in, requireProof);
            if (size == null) return;
            receiverId = handshakeId;
            receiverDensity = size[2];
            s.setSoTimeout(TIMEOUT_MS);
            session(in, size[0], size[1], size[2]);
        } catch (NoInjector e) {
            message(R.string.xd_wireless_need_injector);
        } catch (IOException e) {
            Log.i(TAG, "ended: " + e);
            if (running) message(R.string.xd_wireless_lost, receiverName);
        } catch (RuntimeException e) {
            // The encoder or the display refused this size, or the like: ends this stream, not xdesx
            Log.w(TAG, "stream failed", e);
            finalMessage(R.string.xd_wireless_no_display, String.valueOf(e.getMessage()));
        } finally {
            ended(s);
        }
    }

    /** After the handshake, for a receiver and for a browser alike: the stream until it ends. */
    private void session(DataInputStream in, int width, int height, int dpi) throws IOException {
        startReader(in);
        startPings();
        if(!displayOnly)startClipboardSync();
        int retries = 0;
        while (running) {
            long began = SystemClock.elapsedRealtime();
            boolean injectorDied = stream(width, height, dpi);
            if (!injectorDied || !running) break;
            // It may have changed size since the handshake; and one death an hour is no injector that keeps dying
            width = streamWidth;
            height = streamHeight;
            if (SystemClock.elapsedRealtime() - began > 60_000) retries = 0;
            if (++retries > MAX_INJECTOR_RETRIES) {
                finalMessage(R.string.xd_wireless_injector_lost);
                break;
            }
            Log.i(TAG, "injector died, new one, try " + retries);
            SystemClock.sleep(1000);
        }
    }

    private void ended(Socket s) {
        running = false;
        WebSocket w = webSocket;
        if (w != null) {
            String reason = endReason;
            if (reason != null) {
                try {
                    w.sendText("{\"status\":\"ended\",\"reason\":" + org.json.JSONObject.quote(reason) + "}");
                } catch (IOException ignored) { }
            }
            w.close();
        }
        closeQuietly(s);
        closeQuietly(socket);   // a browser that returned is on another one
        synchronized (writeLock) { resetUdp(); closeRtc(); }
        socket = null;
        webSocket = null;
        webLost = false;
        webClient = null;
        displayId = Display.INVALID_DISPLAY;
        soundCaptured = false;
        keyboardKind = 0;
        // A drag or a held Ctrl from the browser must not stay pressed on the desktop
        if (web || inputReceiver || touchSocket!=null) ui.post(this::releaseWebInput);
        touchSocket=null;
        WebServer.get(context).sessionEnded();
        // A start() waiting for this session goes on from here, in CONNECTING
        if (starting == null) setState(IDLE);
    }

    // --- 网页显示：浏览器经 WebServer 连上后，从这里开始和接收端走同一套消息 ---

    /** Whether the stream goes to a browser (WebServer) rather than xdesx Receiver. */
    boolean isWeb() {
        return web;
    }

    /** Where the browser's mouse and keyboard go. Called on the main thread. */
    void setWebInput(InputSink sink, Runnable returnWindow) {
        webInput = sink;
        webReturnWindow = returnWindow;
        if (sink == null) setWebFullscreen(false);
    }

    private Runnable webReturnWindow;
    private volatile boolean webFullscreen;

    // Publish only transitions and new control sessions, independently of video and pointer traffic.
    void setWebFullscreen(boolean active) {
        if (active == webFullscreen) return;
        webFullscreen = active;
        if (webControl() && displayOnly) pointerWriter.execute(this::sendWebFullscreen);
    }

    private void sendWebFullscreen() {
        synchronized (writeLock) {
            if (!displayOnly || !webControl() || webLost || webSocket == null) return;
            try {
                webSocket.sendText("{\"appFullscreen\":" + webFullscreen + "}");
            } catch (IOException e) {
                Log.i(TAG, "web fullscreen: " + e);
            }
        }
    }

    /**
     * A browser came through WebServer: stream to it over its WebSocket. The caller checked isActive() first.
     * Any thread.
     */
    boolean startWeb(final Socket s, final WebSocket ws, String id, String name, final int width, final int height, final int density,
                     boolean hevc, boolean webRtc, String okJson) {
        ws.onText = text -> webText(ws, text);
        synchronized (writeLock) {
            if (canResume(id)) {
                if (!resumeWeb(s, ws, okJson)) return false;
                webControl = webAllowed(id);
                rtcWanted = webRtc;
                rtcRetryAt = 0;
                rtcRetryMs = RTC_RETRY_MS;
                // It came back because it could not decode HEVC after all
                boolean avc = !hevc && desktopCodec == CODEC_H265;
                if (avc) avcOnly = true;
                if (avc || width != streamWidth || height != streamHeight || density != receiverDensity) {
                    receiverDensity = density;
                    resizeTo = new int[]{width, height};
                }
                return true;
            }
        }
        webHevc = hevc;
        synchronized (writeLock) {
            rtcWanted = webRtc;
            rtcRetryAt = 0;
            rtcRetryMs = RTC_RETRY_MS;
        }
        // Android 12+ refuses a foreground service from the background (ForegroundServiceStartNotAllowedException).
        // WebServer keeps the service in the foreground while the web display is on, so this is only an update; if it
        // fails anyway, nothing has been set yet and the browser is told.
        try {
            context.startForegroundService(new Intent(context, DesktopService.class)
                .putExtra(DesktopService.EXTRA_TITLE, context.getString(R.string.xd_wireless_title, name)));
        } catch (RuntimeException e) {
            Log.w(TAG, "web: no foreground service", e);
            return false;
        }
        try {
            ws.sendText(okJson);
        } catch (IOException e) {
            return false;
        }
        running = true;
        web = true;
        resizeTo = null;
        phonePointer = false;
        webLost = false;
        webClient = id;
        webControl = webAllowed(id);
        receiverId = null;
        receiverDensity = density;
        keyboardKind = 0;
        // These are of the receiver protocol (the handshake sets them): a browser is neither
        inputReceiver = false;
        computer = false;
        endReason = null;
        address = null;
        receiverName = name;
        codes.clear();
        setState(CONNECTING);
        worker = new Thread(() -> {
            try {
                socket = s;
                webSocket = ws;
                s.setTcpNoDelay(true);
                s.setSoTimeout(TIMEOUT_MS);
                out = new DataOutputStream(ws.output());
                session(new DataInputStream(ws.input()), width, height, 0);
            } catch (NoInjector e) {
                finalMessage(R.string.xd_wireless_need_injector);
            } catch (IOException e) {
                Log.i(TAG, "web ended: " + e);
                if (running) message(R.string.xd_wireless_lost, receiverName);
            } catch (RuntimeException e) {
                Log.w(TAG, "web stream failed", e);
                finalMessage(R.string.xd_wireless_no_display, String.valueOf(e.getMessage()));
            } finally {
                ended(s);
            }
        }, "xdesk-web-display");
        worker.start();
        return true;
    }

    // What the browser holds down, main thread: released when the session ends (releaseWebInput)
    private final java.util.Set<Integer> webButtons = java.util.concurrent.ConcurrentHashMap.newKeySet(), webKeys = java.util.concurrent.ConcurrentHashMap.newKeySet();

    /** The phone's touchpad moved. Main thread: the write goes elsewhere. */
    void phonePointerMoved() {
        if (state != STREAMING) return;
        // The touchpad moves the X cursor, which then shows in the picture again (DesktopInput.move): a receiver's
        // placement no longer hides it, so the receiver hides its own pointer until it places again (INPUT_MODE 3)
        if (absolutePlacement && (web || inputReceiver)) {
            placedAbsolutely(false);
            new Thread(this::sendInputMode, "xdesk-input-mode").start();
        }
        if (!web || phonePointer) return;
        phonePointer = true;
        new Thread(() -> {
            try {
                writeMessage(POINTER, new byte[]{1}, 0, 1);
            } catch (IOException ignored) { }
        }, "xdesk-web-pointer").start();
    }

    private void releaseWebInput() {
        releaseWebInput(true);
    }

    /** @param pointerToo false while the browser may come back: its pointer is still the one in use */
    private void releaseWebInput(boolean pointerToo) {
        InputSink sink = webInput;
        if (sink != null) {
            for (int b : webButtons) sink.button(b, false);
            for (int k : webKeys) sink.key(k, false);
            if (displayOnly) sink.touches(android.view.MotionEvent.ACTION_CANCEL, new int[0], new float[0], new float[0]);
            if (pointerToo) sink.pointerGone();
        }
        webButtons.clear();
        webKeys.clear();
        if (pointerToo) {
            // The pointer is gone: the X cursor comes back into the picture (DesktopInput.pointerGone)
            placedAbsolutely(false);
        }
    }

    /** Browser input, plus touch-only messages from a receiver authorized for this socket. */
    private void webInput(int type, byte[] b,Socket peer) {
        final InputSink sink = webInput;
        boolean receiverFinger=displayOnly && !web;
        int generation=touchGeneration;
        if (sink==null) return;
        if (receiverFinger) {
            if (peer==null || peer!=socket || peer!=touchSocket || webLost || (type!=IN_TOUCH && type!=IN_TOUCH_MODE)) return;
        } else if (!(web || inputReceiver)) return;
        final ByteBuffer p = ByteBuffer.wrap(b);
        Runnable r;
        switch (type) {
            case IN_MOVE:
                if (b.length < 4) return;
                final int dx = p.getShort(), dy = p.getShort();
                // Relative moves drive the X cursor in the picture (INPUT_MODE 3)
                if (absolutePlacement) {
                    placedAbsolutely(false);
                    sendInputMode();
                }
                r = () -> sink.move(dx, dy);
                break;
            case IN_ABS:
                if (b.length < 4) return;
                phonePointer = false;
                final float fx = (p.getShort() & 0xffff) / 65535f, fy = (p.getShort() & 0xffff) / 65535f;
                // An absolute placement hides the X cursor (INPUT_MODE 1). XdesxActivity says so itself: not every
                // content of its desktop can (pointerInPicture)
                if (!displayOnly && !absolutePlacement) {
                    placedAbsolutely(true);
                    sendInputMode();
                }
                r = () -> sink.moveToFraction(fx, fy);
                break;
            case IN_BUTTON:
                if (b.length < 2) return;
                final int button = b[0] & 0xff;
                final boolean down = b[1] != 0;
                if (!down && inputReceiver && !computer) imeCheckSoon();
                if (button < 1 || button > 3) return;
                r = () -> {
                    if (down) webButtons.add(button); else webButtons.remove(button);
                    sink.button(button, down);
                };
                break;
            case IN_SCROLL:
                if (b.length < 4) return;
                final int sy = p.getShort(), sx = p.getShort();
                r = () -> sink.scroll(sy, sx);
                break;
            case IN_SCROLL_FINE:
                // FEATURES bit 4: i16 dy, i16 dx in 1/120 of a wheel step, u8 phase (Input: 0 a wheel, 1 to 6)
                if (b.length < 5) return;
                final float fineY = p.getShort() / 120f, fineX = p.getShort() / 120f;
                final int phase = b[4] & 0xff;
                if (phase > io.github.n2ray.xdesx.input.Input.MOMENTUM_END) return;
                r = () -> sink.scrollFine(fineY, fineX, phase);
                break;
            case IN_KEY:
                if (b.length < 3) return;
                final int scan = p.getShort() & 0xffff;
                final boolean pressed = b[2] != 0;
                if (scan == 0 || scan > 767) return;
                r = () -> {
                    if (pressed) webKeys.add(scan); else webKeys.remove(scan);
                    sink.key(scan, pressed);
                };
                break;
            case IN_TEXT:
                if (b.length == 0 || b.length > 4096) return;
                final String text = new String(b, StandardCharsets.UTF_8);
                r = () -> sink.text(text);
                break;
            case IN_LAYOUT:
                if (b.length == 0 || b.length > 8) return;
                final String layout = new String(b, StandardCharsets.US_ASCII);
                r = () -> sink.browserLayout(layout);
                break;
            case IN_ANDROID:
                if (b.length != 1) return;
                final int androidButton = b[0];
                r = () -> sink.androidButton(androidButton);
                break;
            case IN_TOUCH: {
                // FEATURES bit 5: u8 action (MotionEvent's, masked), u8 its pointer index, u8 n, n times u8 id, u16 x, u16 y
                if (b.length < 3) return;
                int masked = b[0] & 0xff, index = b[1] & 0xff, n = b[2] & 0xff;
                if (n == 0 || n > 10 || b.length < 3 + 5 * n || index >= n) return;
                if (masked>6 || masked==4 || (masked<=1 && n!=1) || (masked>=5 && n<2)) return;
                final int[] ids = new int[n];
                final float[] tx = new float[n], ty = new float[n];
                p.position(3);
                int seen=0;
                for (int k = 0; k < n; k++) {
                    ids[k] = p.get() & 0xff;
                    if (ids[k]>31 || (seen & (1<<ids[k]))!=0) return;
                    seen |= 1<<ids[k];
                    tx[k] = (p.getShort() & 0xffff) / 65535f;
                    ty[k] = (p.getShort() & 0xffff) / 65535f;
                }
                final int action = masked | index << android.view.MotionEvent.ACTION_POINTER_INDEX_SHIFT;
                if (inputReceiver && !computer && masked == android.view.MotionEvent.ACTION_UP) imeCheckSoon();
                r = () -> sink.touches(action, ids, tx, ty);
                break;
            }
            case IN_TOUCH_MODE: {
                if (b.length != 1) return;
                final boolean tablet = b[0] != 0;
                r = () -> sink.touchMode(tablet);
                break;
            }
            case IN_CHOOSE:
                final String chosen = new String(b, StandardCharsets.UTF_8);
                r = () -> sink.chooseApp(chosen);
                break;
            default:
                return;
        }
        boolean plainInput = type == IN_MOVE || type == IN_ABS || type == IN_BUTTON || type == IN_SCROLL || type == IN_SCROLL_FINE
                || type == IN_KEY || type == IN_TEXT;
        if (receiverFinger) {
            ui.post(() -> {
                if (generation==touchGeneration && peer==touchSocket && peer==socket && sink==webInput && !web && !webLost) r.run();
            });
        } else if (plainInput && inputReceiver && sink.anyThread()) r.run();
        else ui.post(r);
    }

    static final class OutgoingFile {
        final String name;
        final ParcelFileDescriptor file;

        OutgoingFile(String name, ParcelFileDescriptor file) {
            this.name = name;
            this.file = file;
        }
    }

    private static final int FILE_CHUNK = 64 * 1024;
    private final java.util.concurrent.ExecutorService fileSender = java.util.concurrent.Executors.newSingleThreadExecutor();

    boolean canSendFiles() {
        return inputReceiver && state == STREAMING && !webLost;
    }

    /** To the computer's Downloads, one after the other. Takes over the files. */
    void sendFiles(java.util.List<OutgoingFile> files) {
        for (OutgoingFile f : files) fileSender.execute(() -> sendFile(f));
    }

    private void sendFile(OutgoingFile f) {
        Socket session = socket;
        try (java.io.InputStream in = new ParcelFileDescriptor.AutoCloseInputStream(f.file)) {
            byte[] name = f.name.getBytes(StandardCharsets.UTF_8);
            if (!canSendFiles()) throw new IOException("not connected");
            writeMessage(FILE_START, name, 0, name.length);
            byte[] chunk = new byte[FILE_CHUNK];
            int n;
            while ((n = in.read(chunk)) > 0) {
                if (!canSendFiles() || socket != session) throw new IOException("connection changed");
                writeMessage(FILE_DATA, chunk, 0, n);
            }
            writeMessage(FILE_END, chunk, 0, 0);
            message(R.string.xd_share_sent, f.name);
        } catch (IOException e) {
            Log.i(TAG, "file not sent: " + e);
            try {
                // An empty name: the computer forgets what it has of this file
                writeMessage(FILE_START, new byte[0], 0, 0);
            } catch (IOException ignored) { }
            message(R.string.xd_share_failed, f.name);
        }
    }

    /** The apps a computer can switch to, as lines of key, tab, label. */
    void sendApps(String lines) {
        new Thread(() -> {
            try {
                byte[] b = lines.getBytes(StandardCharsets.UTF_8);
                writeMessage(APPS, b, 0, b.length);
            } catch (IOException ignored) { }
        }, "xdesk-wireless-apps").start();
    }

    // A file dropped on a computer's window, into Downloads. On the reader thread, in order.
    private android.net.Uri fileUri;
    private java.io.OutputStream fileOut;
    private String fileName;

    private void fileStart(String name) {
        fileEnd(false);
        if (name.isEmpty()) return;
        fileName = name.replace('/', '_');
        android.content.ContentValues v = new android.content.ContentValues();
        v.put(android.provider.MediaStore.Downloads.DISPLAY_NAME, fileName);
        v.put(android.provider.MediaStore.Downloads.IS_PENDING, 1);
        android.content.ContentResolver r = context.getContentResolver();
        try {
            fileUri = r.insert(android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
            fileOut = fileUri != null ? r.openOutputStream(fileUri) : null;
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "file", e);
            fileOut = null;
        }
    }

    private void fileData(byte[] b) {
        if (fileOut == null) return;
        try {
            fileOut.write(b);
        } catch (IOException e) {
            Log.w(TAG, "file", e);
            fileEnd(false);
        }
    }

    private void fileEnd(boolean complete) {
        android.content.ContentResolver r = context.getContentResolver();
        if (fileOut != null) {
            try {
                fileOut.close();
            } catch (IOException e) {
                complete = false;
            }
        }
        if (fileUri != null) {
            if (complete) {
                android.content.ContentValues v = new android.content.ContentValues();
                v.put(android.provider.MediaStore.Downloads.IS_PENDING, 0);
                r.update(fileUri, v, null, null);
                message(R.string.xd_file_saved, fileName);
            } else {
                r.delete(fileUri, null, null);
            }
        }
        fileOut = null;
        fileUri = null;
    }

    /**
     * Returns width, height and density, or null when the receiver said no or the user gave up.
     *
     * @param requireProof an automatic reconnection: the receiver must prove it holds the saved token, and pairing
     *     (which a network impostor could ask for) is not started here.
     */
    private int[] handshake(DataInputStream in, boolean requireProof) throws IOException {
        final String phoneNonce = randomHex(32);
        String receiverNonce = "";
        synchronized (writeLock) {
            out.write(MAGIC);
            out.writeByte(VERSION);
            writeString(phoneId());
            writeString(phoneName());
            writeString(phoneNonce);
            out.flush();
        }
        boolean wrong = false, proven = false, pairedHere = false;
        while (true) {
            int status = in.readUnsignedByte();
            String id = readString(in), name = readString(in);
            if (!name.isEmpty()) receiverName = name;
            if (status == CHALLENGE) {
                // The id is only a claim: anyone can announce it. The token is used, never sent, and only for a
                // receiver that has shown it holds it; otherwise it is a new pairing, and the code decides
                String nonce = readString(in), theirs = readString(in);
                receiverNonce = nonce;
                String token = prefs.getString("token_" + id, "");
                String answer = "";
                if (!token.isEmpty() && !theirs.isEmpty() && java.security.MessageDigest.isEqual(
                        proof(token, "receiver", id, phoneNonce, nonce).getBytes(StandardCharsets.UTF_8),
                        theirs.getBytes(StandardCharsets.UTF_8))) {
                    answer = proof(token, "phone", id, phoneNonce, nonce);
                    proven = true;
                }
                if (requireProof && !proven) {
                    // An automatic connection only goes to the receiver that was paired; not even a code prompt.
                    // No answer is sent: closing first is not a pairing the receiver could count as failed
                    Log.i(TAG, "receiver " + receiverName + " did not prove the token");
                    return null;
                }
                synchronized (writeLock) {
                    writeString(answer);
                    out.flush();
                }
                continue;
            }
            if (status == OK) {
                // An OK can come from anyone: take it only from the receiver that proved the saved token here, or
                // from one that has just taken the code the user typed here. Never store a token on a stranger's word
                if (!proven && !pairedHere) {
                    Log.i(TAG, "receiver " + receiverName + " sent OK without proof");
                    if (requireProof) return null;
                    throw new IOException("receiver did not prove its token");
                }
                String token = readString(in);
                if (!token.isEmpty()) prefs.edit().putString("token_" + id, token).apply();
                int w = in.readUnsignedShort(), h = in.readUnsignedShort(), dpi = in.readUnsignedShort();
                int refresh = in.readUnsignedShort();
                int codecs = in.readUnsignedByte();   // H.264 is always there
                videoWire = (codecs & VideoWire.CAP) == 0 ? null : new VideoWire(
                        token.isEmpty() ? prefs.getString("token_" + id, "") : token, phoneNonce, receiverNonce);
                linuxCap = false;
                receiverOptions = 0;
                receiverCodecs = codecs;
                receiverFps = (codecs & UdpSender.PROBE_CAP) != 0 ? Math.min(120, refresh) : 60;
                synchronized (writeLock) {
                    moonlightProfile.reset();
                    udpDisabled = false;
                    retry.reset();
                }
                inputReceiver = !displayOnly && (codecs & CODECS_SENDS_INPUT) != 0;
                computer = inputReceiver && (codecs & CODECS_NOT_COMPUTER) == 0;
                if (computer) prefs.edit().putString("auto_receiver", id).apply();
                Log.i(TAG, "receiver " + receiverName + " wants " + w + "x" + h + " at " + dpi + " dpi");
                // It comes from the network: even, and a size encoders take, as for a browser
                int[] size = WebAddress.fit(w, h, wired());
                handshakeId = id;
                receiverSize = size;
                return new int[]{size[0], size[1], densityFor(dpi, w, size[0])};
            }
            if (status == PAIR) {
                if (requireProof) {
                    // Only the code on the real receiver can pair; an automatic connection does not ask for one
                    Log.i(TAG, "receiver " + receiverName + " asked for a code on an automatic connection");
                    return null;
                }
                String code = askCode(wrong);
                if (code == null) return null;
                synchronized (writeLock) {
                    writeString(code);
                    out.flush();
                }
                pairedHere = true;
                wrong = true;
                continue;
            }
            message(status == BUSY ? R.string.xd_wireless_busy : status == BAD_VERSION ? R.string.xd_wireless_version
                : R.string.xd_wireless_refused, receiverName);
            return null;
        }
    }

    private String askCode(final boolean wrongBefore) {
        codes.clear();
        final String name = receiverName;
        ui.post(() -> {
            if (listener != null) listener.onWirelessPairing(name, wrongBefore, code -> codes.offer(code != null ? code : ""));
            else codes.offer("");
        });
        try {
            String code = codes.poll(PAIRING_MS, TimeUnit.MILLISECONDS);
            return code == null || code.isEmpty() || !running ? null : code;
        } catch (InterruptedException e) {
            return null;
        }
    }

    /** Made once per install, so the receiver remembers this phone. */
    private String phoneId() {
        String id = prefs.getString("phone_id", null);
        if (id == null) {
            byte[] b = new byte[16];
            new SecureRandom().nextBytes(b);
            StringBuilder s = new StringBuilder();
            for (byte x : b) s.append(String.format("%02x", x));
            id = s.toString();
            prefs.edit().putString("phone_id", id).apply();
        }
        return id;
    }

    private String phoneName() {
        String n = Settings.Global.getString(context.getContentResolver(), "device_name");
        return n != null && !n.isEmpty() ? n : Build.MODEL;
    }

    /** See receiver/PROTOCOL.md, Handshake. */
    private String proof(String token, String label, String receiverId, String phoneNonce, String receiverNonce) {
        try {
            javax.crypto.Mac mac = javax.crypto.Mac.getInstance("HmacSHA256");
            mac.init(new javax.crypto.spec.SecretKeySpec(token.getBytes(StandardCharsets.UTF_8), "HmacSHA256"));
            return hex(mac.doFinal((label + "\n" + phoneId() + "\n" + receiverId + "\n" + phoneNonce + "\n" + receiverNonce)
                .getBytes(StandardCharsets.UTF_8)));
        } catch (java.security.GeneralSecurityException e) {
            throw new IllegalStateException(e);
        }
    }

    private static String randomHex(int bytes) {
        byte[] b = new byte[bytes];
        new java.security.SecureRandom().nextBytes(b);
        return hex(b);
    }

    private static String hex(byte[] b) {
        StringBuilder s = new StringBuilder(b.length * 2);
        for (byte x : b) s.append(Character.forDigit((x >> 4) & 15, 16)).append(Character.forDigit(x & 15, 16));
        return s.toString();
    }

    private void writeString(String s) throws IOException {
        byte[] b = s.getBytes(StandardCharsets.UTF_8);
        out.writeShort(b.length);
        out.write(b);
    }

    private static String readString(DataInputStream in) throws IOException {
        int n = in.readUnsignedShort();
        if (n > 1024) throw new IOException("string of " + n + " bytes");
        byte[] b = new byte[n];
        in.readFully(b);
        return new String(b, StandardCharsets.UTF_8);
    }

    // --- 消息 ---

    private void writeMessage(int type, byte[] head, ByteBuffer data, int size) throws IOException {
        synchronized (writeLock) {
            // Recheck under the same lock as the first AAC packet, even for an in-flight Opus encode.
            if (type == AUDIO_DATA || type == VideoWire.OPUS) {
                MacPass pass = macPass;
                if (pass != null && pass.directSound()) return;
                // End the previous run only when the mixer actually takes over.
                if (pass != null && pass.lastAudioNs != 0) pass.closeLane();
            }
            if (webLost) return;
            DataOutputStream o = out;
            if (o == null) throw new IOException("not connected");
            try {
                long began = System.nanoTime();
                o.writeByte(type);
                o.writeInt(head.length + size);
                o.write(head);
                if (size > 0 && data.hasArray()) {
                    int pos = data.position();
                    o.write(data.array(), data.arrayOffset() + pos, size);
                    data.position(pos + size);
                } else if (size > 0) {
                    if (videoScratch == null) videoScratch = new byte[64 * 1024];
                    for (int left = size; left > 0;) {
                        int n = Math.min(left, videoScratch.length);
                        data.get(videoScratch, 0, n);
                        o.write(videoScratch, 0, n);
                        left -= n;
                    }
                }
                o.flush();
                writeNanos.addAndGet(System.nanoTime() - began);
            } catch (IOException e) {
                if (!connectionLost()) throw e;
                closeQuietly(socket);
                return;
            }
            lastWrite = SystemClock.uptimeMillis();
        }
    }

    /** Under writeLock. True if this is a browser's session, which now waits for the browser to return. */
    private boolean connectionLost() {
        // Every receiver that got through its handshake, not only computers: DISPLAY.md §5.4
        if (!running || (!web && receiverId == null)) return false;
        if (!webLost) {
            resetUdp();
            closeRtc();
            if (macPass != null) { macPass.dead = true; macPass.closeLane(); macPass = null; }
            firstOutputDeadline = 0;
            webLost = true;
            endCapture();
            touchSocket=null;
            long grace = web ? GRACE_MS : RECEIVER_GRACE_MS;
            graceUntil = SystemClock.uptimeMillis() + grace;
            Log.i(TAG, (web ? "browser" : "receiver") + " gone, keeping the display for " + grace + " ms");
            ui.post(() -> releaseWebInput(false));
            if (!web) {
                reconnectReceiver();
                notifyChanged();
            }
        }
        return true;
    }

    /** The same browser, back in time. The display takes its size. */
    private boolean canResume(String id) {
        return web && running && webLost && id.equals(webClient) && SystemClock.uptimeMillis() <= graceUntil;
    }

    /** Whether a browser with this id would take over the waiting session rather than be busy. */
    boolean webResumable(String id) {
        synchronized (writeLock) {
            return canResume(id);
        }
    }

    /**
     * The browser that has the stream opened the page again, by hand: the old page lets go of it. Chrome on an iPad loads
     * a page while its address is typed and then again, each in its own size, and the first may still be connected.
     * Without writeLock, which a write to the old page may hold; closing its socket ends that write.
     */
    void webReopened(String id) {
        Socket s = socket;
        if (web && running && !webLost && id.equals(webClient)) closeQuietly(s);
    }

    /** Under writeLock. Gives the session to the browser's new connection: the stream starts over from a key frame. */
    private boolean resumeWeb(Socket s, WebSocket ws, String okJson) {
        try {
            s.setTcpNoDelay(true);
            s.setSoTimeout(TIMEOUT_MS);
            ws.sendText(okJson);
            socket = s;
            webSocket = ws;
            out = new DataOutputStream(ws.output());
            webLost = false;
            restartStream();
            sendWebFullscreen();
            startReader(new DataInputStream(ws.input()));
            Log.i(TAG, "browser back, same display");
            return true;
        } catch (IOException e) {
            Log.i(TAG, "resume: " + e);
            return false;
        }
    }

    /** Under writeLock, on a new connection: the stream starts over from a key frame. */
    private void restartStream() throws IOException {
        resetUdp();
        closeRtc();
        sentInputMode = -1;
        sentCursor = null;
        // The X cursor is back in the picture until this connection places its pointer
        placedAbsolutely(false);
        videoFormat(desktopCodec, streamWidth, streamHeight, false);
        sendFeatures();
        byte[] config = lastConfig;
        if (config != null) {
            byte[] head = ByteBuffer.allocate(9).putLong(0).put((byte) 1).array();
            tcpFrame(head, ByteBuffer.wrap(config));
            offerUdp();
        }
        // The receiver on this connection may be a fresh one (a browser that reloaded): its settings start over too
        sendSettings();
        // Its pointer must follow the picture from the first frame, not half a second later (sentInputMode was -1)
        sendInputMode();
        lastSyncRequest = 0;
        keyFrameWanted = true;
        pictureDueAt = SystemClock.uptimeMillis() + PICTURE_WAIT_MS;
    }

    /**
     * FEATURES (18), right after the session starts and again with every new connection: what this phone understands.
     * bit 0 the ANDROID actions 4 and 5, bit 1 a Mac keyboard (KEYBOARD) whose Command comes as Meta, bit 2 SETTINGS,
     * bit 3 the picture-cursor signal (INPUT_MODE 3), so a receiver hides its own pointer when the picture has one.
     * bit 4 SCROLL_FINE (33): fractions of a wheel step with their phase, from a trackpad.
     */
    private void sendFeatures() throws IOException {
        ByteBuffer b = ByteBuffer.allocate(4)
                .putInt(FEATURE_ACTIONS | FEATURE_RAW_COMMAND | FEATURE_SETTINGS | FEATURE_PICTURE_CURSOR
                        | FEATURE_SCROLL_FINE | FEATURE_TOUCH | FEATURE_TOUCH_MODE);
        writeMessage(FEATURES, b.array(), 0, 4);
    }

    boolean clipboardSyncOn() {
        return prefs.getBoolean("clipboard_sync", true);
    }

    void setClipboardSync(boolean on) {
        prefs.edit().putBoolean("clipboard_sync", on).apply();
    }

    /** Android receivers interpret their own fingers. Browser gestures run here, computers send wheel steps. */
    void scrollDirectionChanged() {
        if (state != STREAMING || !inputReceiver || computer) return;
        pointerWriter.execute(() -> {
            try {
                sendSettings();
            } catch (IOException e) {
                Log.i(TAG, "settings: " + e);
            }
        });
    }

    /** At stream start, reconnect and live changes, including sessions started before the desktop UI. */
    private void sendSettings() throws IOException {
        if (!inputReceiver || computer) return;
        SharedPreferences panel = context.getSharedPreferences("xdesx-panel", Context.MODE_PRIVATE);
        synchronized (writeLock) {
            boolean natural = panel.getBoolean("reverse", false);
            byte[] b = ("{\"naturalScroll\":" + natural + "}").getBytes(StandardCharsets.UTF_8);
            writeMessage(SETTINGS, b, 0, b.length);
        }
    }

    /** A computer that was connected to and may be again without asking. Null if there is none or it was disconnected by hand. */
    String autoReceiverId() {
        return prefs.getString("auto_receiver", null);
    }

    void forgetAutoReceiver() {
        prefs.edit().remove("auto_receiver").apply();
    }

    /** The phone's clipboard to a computer, when it changes: what it had when the session began stays. */
    /** Whether the computer is looking at the Termux desktop, which takes any text, or at Android apps. */
    private volatile boolean desktopShown;
    private volatile int sentInputMode = -1;

    // Where the phone's input method is on a tablet's picture: there a tablet touches the keys, elsewhere it may be a
    // touchpad. Android says nothing about it, so a tap is followed by a few looks, and while it shows it is looked at
    // every second. dumpsys is not cheap, hence not all the time
    private volatile int imeSent = -1;
    private android.os.Handler imeWatch;
    private final Runnable imeCheck = this::checkIme;

    private synchronized android.os.Handler imeWatch() {
        if (imeWatch == null) {
            android.os.HandlerThread t = new android.os.HandlerThread("xdesk-ime");
            t.start();
            imeWatch = new android.os.Handler(t.getLooper());
        }
        return imeWatch;
    }

    private void imeCheckSoon() {
        android.os.Handler h = imeWatch();
        h.removeCallbacks(imeCheck);
        for (long ms : IME_CHECKS_MS) h.postDelayed(imeCheck, ms);
    }

    private void checkIme() {
        IInjector i = injector;
        int h = streamHeight, id = displayId;
        if (i == null || h <= 0 || state != STREAMING || webLost) return;
        int area = IME_NONE;
        try {
            int top = i.imeTop(id);
            if (top >= 0 && top < h) area = (int) ((long) top * 65535 / h);
        } catch (RemoteException e) {
            return;
        }
        if (area != IME_NONE) {
            imeWatch().removeCallbacks(imeCheck);
            imeWatch().postDelayed(imeCheck, IME_WATCH_MS);
        }
        if (area == imeSent) return;
        try {
            writeMessage(IME_AREA, new byte[]{(byte) (area >> 8), (byte) area}, 0, 2);
            imeSent = area;
        } catch (IOException e) {
            Log.i(TAG, "input method area: " + e);
        }
    }

    /** The Android app on the display takes touches, not a mouse: a tablet receiver then passes fingers on, not a touchpad. */
    private volatile boolean touchMode;

    void setTouchMode(boolean on) {
        if (touchMode == on) return;
        touchMode = on;
        // Both sides show the new mode at once, not at the next poll (and sockets are not for the main thread)
        if (running && (web || inputReceiver)) new Thread(this::sendInputMode, "xdesk-input-mode").start();
    }

    /** TOUCH_MODE (35) back to a receiver that asked: the app in front cannot switch, the receiver switches itself. */
    void refuseTouchMode() {
        if (!running || !inputReceiver) return;
        new Thread(() -> {
            synchronized (writeLock) {
                try {
                    writeMessage(IN_TOUCH_MODE, new byte[]{0}, 0, 1);
                } catch (IOException e) {
                    Log.i(TAG, "touch mode: " + e);
                }
            }
        }, "xdesk-touch-mode").start();
    }

    void setDesktopShown(boolean on) {
        if (on == desktopShown) return;
        desktopShown = on;
        if (on) ShareHub.get(context).desktopShown();
    }

    /** The last pointer message placed the pointer absolutely: over X the X cursor is hidden then (DesktopInput). */
    private volatile boolean absolutePlacement;

    /**
     * A computer or a browser that places its pointer shows that pointer itself: xdesx's own surfaces then draw no
     * arrow of their own (CursorOverlay.receiverPointer) and are not counted as a cursor in the picture. Worked out
     * again when the content changes (setDesktopCursor).
     */
    private void placedAbsolutely(boolean on) {
        absolutePlacement = on;
        CursorOverlay.receiverPointer = on && (computer || web);
    }

    /** An Android receiver (codecs bits 7 and 6): it hides its own pointer when the picture has a cursor, so the
     *  phone keeps drawing its arrow for its absolute placements (AppSession.remoteHidesPointer). */
    boolean receiverHidesPointer() {
        return inputReceiver && !computer;
    }

    private void sendInputMode() {
        // INPUT_MODE 3, for a receiver with FEATURES bit 3: the desktop's cursor is in the picture (X driven by
        // relative moves), hide this device's own pointer. 1: the desktop's cursor is hidden (X placed
        // absolutely), show it. A computer knows 0 and 1 and takes anything else as the desktop. xdesx Receiver
        // hides its pointer over Android content anyway, and keeps its touch mode (2).
        // Worked out, compared and sent under the write lock: three threads call this, and a mode sent out of order
        // against the one recorded was never sent again (no pointer at all on the receiver)
        synchronized (writeLock) {
            int mode = displayOnly ? absolutePlacement ? 1 : 3 : !desktopShown ? touchMode && !computer ? 2 : 0 : !absolutePlacement ? 3 : 1;
            if (mode == sentInputMode || webLost) return;
            try {
                writeMessage(INPUT_MODE, new byte[]{(byte) mode}, 0, 1);
                sentInputMode = mode;
            } catch (IOException e) {
                Log.i(TAG, "input mode: " + e);
            }
        }
    }

    private static final class CursorImage {
        final android.graphics.Bitmap image;
        final int x, y;
        CursorImage(android.graphics.Bitmap image, int x, int y) { this.image = image; this.x = x; this.y = y; }
    }
    private volatile CursorImage cursorImage;
    private CursorImage sentCursor;
    private final java.util.concurrent.ExecutorService pointerWriter = java.util.concurrent.Executors.newSingleThreadExecutor();

    /** The desktop's cursor in pixels of the picture, with its hot spot. A browser's own pointer takes its shape. */
    void cursorImage(android.graphics.Bitmap image, int x, int y) {
        cursorImage = image == null ? null : new CursorImage(image, x, y);
        if (web && absolutePlacement) pointerWriter.execute(this::syncPointer);
    }

    /** The desktop output's pointer: in the picture, or the browser's own in its place. Main thread. */
    void pointerInPicture(boolean in) {
        if (!web || absolutePlacement != in) return;
        placedAbsolutely(!in);
        pointerWriter.execute(this::syncPointer);
    }

    private void syncPointer() {
        synchronized (writeLock) {
            sendInputMode();
            CursorImage c = cursorImage;
            if (!absolutePlacement || c == null || c == sentCursor || webLost || webSocket == null) return;
            java.io.ByteArrayOutputStream png = new java.io.ByteArrayOutputStream();
            c.image.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, png);
            try {
                webSocket.sendText("{\"cursor\":\"data:image/png;base64," + android.util.Base64.encodeToString(png.toByteArray(),
                        android.util.Base64.NO_WRAP) + "\",\"x\":" + c.x + ",\"y\":" + c.y + "}");
                sentCursor = c;
            } catch (IOException e) {
                Log.i(TAG, "web cursor: " + e);
            }
        }
    }

    /** Pixels of the picture per CSS pixel of the page: its fingers and distances are measured with it. */
    float webScale() {
        return receiverDensity > 0 ? receiverDensity / 160f : 1;
    }

    /** This stream's receiver in the shared clipboard, null for a browser or between streams. */
    private volatile ShareHub.Endpoint clipEndpoint;
    /** One per stream: the input-mode thread and the clipboard writer of an older one stop. */
    private volatile int clipGeneration;

    /**
     * A receiver that sends input takes part in the shared clipboard (ShareHub) for the stream; a browser does not.
     * The same thread keeps INPUT_MODE up to date, as before.
     */
    private void startClipboardSync() {
        final boolean shares = inputReceiver;
        final int generation = ++clipGeneration;
        // Its own writer: a receiver on a weak link must not hold up the hub, which serves every device
        final java.util.concurrent.ExecutorService writer = java.util.concurrent.Executors.newSingleThreadExecutor();
        final ShareHub.Endpoint endpoint = text -> {
            final byte[] bytes = text.getBytes(StandardCharsets.UTF_8);
            if (webLost || !running || generation != clipGeneration || bytes.length > MAX_CLIPBOARD) return false;
            try {
                writer.execute(() -> {
                    if (webLost || !running || generation != clipGeneration || !clipboardSyncOn()) return;
                    try {
                        writeMessage(CLIPBOARD, bytes, 0, bytes.length);
                    } catch (IOException e) {
                        Log.i(TAG, "clipboard: " + e);
                    }
                });
                return true;
            } catch (java.util.concurrent.RejectedExecutionException e) {
                return false;  // the stream has just ended
            }
        };
        clipEndpoint = shares ? endpoint : null;
        String name = receiverId != null ? receiverId : receiverName;
        if (shares) ShareHub.get(context).join(endpoint, "receiver:" + name);
        new Thread(() -> {
            try {
                // Ends with this stream also when the next one starts within a sleep (running true again)
                while (running && generation == clipGeneration) {
                    SystemClock.sleep(CLIPBOARD_POLL_MS);
                    // INPUT_MODE changes with the content and the pointer: to an input receiver and a browser alike
                    if (generation == clipGeneration) sendInputMode();
                }
            } finally {
                if (shares) ShareHub.get(context).leave(endpoint);
                writer.shutdown();
            }
        }, "xdesk-input-mode").start();
    }

    private void notifyChanged() {
        ui.post(() -> {
            if (listener != null) listener.onWirelessChanged();
        });
    }

    /** The computer or browser whose keyboard and mouse this stream takes, null without one. */
    String inputSource() {
        return (web || inputReceiver) && state == STREAMING ? receiverName : null;
    }

    /** The receiver's keyboard kind this session (KEYBOARD): KEYBOARD_MAC for a Mac keyboard, 0 for a PC-style one. */
    int keyboardKind() {
        return keyboardKind;
    }

    /** A computer's connection is gone and is being looked for. */
    boolean reconnecting() {
        return inputReceiver && webLost;
    }

    private boolean wired() {
        return LOOPBACK.equals(address);
    }

    /** Main thread. A computer found a cable: to it, keeping the session if it is already streaming there another way. */
    void connectFromComputer(String host, int port, String name) {
        if (running && computer) {
            if (host.equals(address)) return;
            preferHost = host;
            closeQuietly(socket);
            return;
        }
        if (running && host.equals(address)) return;
        // Streaming to a tablet, a projector or a browser: a computer that happens to be plugged in does not take it
        if (running) {
            Log.i(TAG, "busy with " + receiverName + ", not moving to " + name);
            message(R.string.xd_wireless_in_use, receiverName, name != null ? name : host);
            return;
        }
        start(host, port, name);
    }

    /** A computer's connection is gone, as when a cable is pulled: the session waits and looks for another way there. */
    private void reconnectReceiver() {
        new Thread(() -> {
            while (running && webLost && SystemClock.uptimeMillis() <= graceUntil) {
                ArrayList<String> hosts = new ArrayList<>();
                String preferred = preferHost;
                if (preferred != null) hosts.add(preferred);
                if (address != null && !hosts.contains(address)) hosts.add(address);
                for (String a : receiverAddresses) if (!a.isEmpty() && !hosts.contains(a)) hosts.add(a);
                for (String host : hosts) {
                    if (!running || !webLost) return;
                    if (backTo(host)) return;
                }
                SystemClock.sleep(RECONNECT_PAUSE_MS);
            }
        }, "xdesk-wireless-reconnect").start();
    }

    private boolean backTo(String host) {
        Socket s = new Socket();
        String before = address;
        try {
            s.setTcpNoDelay(true);
            s.connect(new InetSocketAddress(host, receiverPort), RECONNECT_CONNECT_MS);
            s.setSoTimeout(TIMEOUT_MS);
            DataInputStream in = new DataInputStream(new BufferedInputStream(s.getInputStream(), 1 << 16));
            synchronized (writeLock) {
                address = host;
                socket = s;
                out = new DataOutputStream(new BufferedOutputStream(s.getOutputStream(), 1 << 16));
            }
            String expected = receiverId, name = receiverName;
            // A reconnection is automatic too: only the receiver that proves the saved token gets the display back
            int[] size = handshake(in, true);
            if (size == null) throw new IOException("refused");
            // Only the same receiver takes up the kept display, whoever answers at its old address
            if (expected != null && !expected.equals(handshakeId)) {
                receiverName = name;
                throw new IOException("another receiver " + handshakeId);
            }
            receiverDensity = size[2];
            synchronized (writeLock) {
                webLost = false;
                preferHost = null;
                if (desktopCodec == CODEC_H265 && (!advancedVideo() || (receiverCodecs & CODECS_H265) == 0)) {
                    avcOnly = true;
                    lastConfig = null;
                    desktopCodec = CODEC_H264;
                    // Recreate even when the returning receiver asks for the same size.
                    restartEncoder = true;
                }
                restartStream();
                // The new connection has no AudioTrack, even if capture survived on this phone.
                ParcelFileDescriptor route = soundPipe;
                if (route != null && route == formattedSound) {
                    announceSound(route);
                    Log.i(TAG, "reconnected receiver audio format restored");
                }
                startReader(in);
            }
            // Also at the same size: a cable and a network get different encoders
            resizeTo = new int[]{size[0], size[1]};
            Log.i(TAG, "receiver back on " + host);
            notifyChanged();
            return true;
        } catch (IOException e) {
            Log.i(TAG, "not back on " + host + ": " + e);
            address = before;
            closeQuietly(s);
            return false;
        }
    }

    private void writeMessage(int type, byte[] payload, int offset, int size) throws IOException {
        synchronized (writeLock) {
            if (webLost) return;
            DataOutputStream o = out;
            if (o == null) throw new IOException("not connected");
            try {
                o.writeByte(type);
                o.writeInt(size);
                o.write(payload, offset, size);
                o.flush();
            } catch (IOException e) {
                if (!connectionLost()) throw e;
                closeQuietly(socket);
                return;
            }
            lastWrite = SystemClock.uptimeMillis();
        }
    }

    private void startReader(final DataInputStream in) {
        final Socket mine = socket;
        new Thread(() -> {
            try {
                while (running) {
                    int type = in.readUnsignedByte();
                    int size = in.readInt();
                    if (size < 0 || size > MAX_PAYLOAD) throw new IOException("bad size " + size);
                    byte[] b = new byte[size];
                    in.readFully(b);
                    if (type == VideoWire.AUDIO_FEEDBACK || type == VideoWire.CURSOR_ACK) {
                        DesktopSound desktop = desktopSound;
                        if (type == VideoWire.AUDIO_FEEDBACK && socket == mine && desktop != null && desktop.active())
                            desktop.lane.feedback(b);
                        MacPass pass = macPass;
                        if (socket != mine || webLost || pass == null || !pass.confirmed()) continue;
                        AudioLane.Sender lane = pass.lane;
                        if (type == VideoWire.AUDIO_FEEDBACK && lane != null) lane.feedback(b);
                        if (type == VideoWire.CURSOR_ACK && size == 16) pass.cursorAck(ByteBuffer.wrap(b));
                        continue;
                    }
                    if (type == VideoWire.OPTIONS && (size == 1 || size == 2)) {
                        synchronized (writeLock) {
                            if (socket == mine && !webLost && advancedVideo()) {
                                boolean wasMoon = moonlightEnabled();
                                receiverOptions = b[0] & 255;
                                linuxCap = size == 2 && (b[1] & VideoWire.LINUX_OPUS_CAP) != 0;
                                if (!linuxCap) closeDesktopSound();
                                if (macPass != null && (receiverOptions & VideoWire.MAC_AUDIO_CAP) == 0)
                                    macPass.closeLane();
                                // A cached desktop config can start a legacy probe before OPTIONS
                                // arrives. Replace only a pending probe, never a playing stream.
                                if (!wasMoon && moonlightEnabled() && udp != null && udp.probing()) {
                                    byte[] cancel = udp.stop();
                                    resetUdp();
                                    writeMessage(UdpSender.STOP, cancel, 0, cancel.length);
                                    offerUdp();
                                }
                            }
                        }
                        continue;
                    }
                    if (type == VideoWire.STATUS || type == VideoWire.TIMING || type == VideoWire.DIAGNOSTICS
                            || type == VideoWire.PLAYBACK || type == VideoWire.PIPELINE || type == VideoWire.AV_SYNC) {
                        synchronized (writeLock) {
                            if (socket != mine || webLost || !advancedVideo()) continue;
                            ByteBuffer report = ByteBuffer.wrap(b);
                            if (type == VideoWire.STATUS && size == 5) outputStatus(report.getInt(), report.get() == 1);
                            if (type == VideoWire.DIAGNOSTICS && size == 24 && report.getInt() == videoEpoch)
                                Log.i(TAG, "receiver #" + videoEpoch + " input_retries=" + report.getInt()
                                        + " timeouts=" + report.getInt() + " decoder_resets=" + report.getInt()
                                        + " stale_outputs=" + report.getInt() + " auth_rejects=" + report.getInt());
                            if (type == VideoWire.AV_SYNC && (size == 32 || size == 36) && report.getInt() == videoEpoch)
                                Log.i(TAG, "receiver #" + videoEpoch + (macPass == null ? " linux_audio_mode=" : " mac_audio_mode=") + report.getInt()
                                        + " av_samples=" + report.getInt() + " audio_late_ms=" + report.getInt()/1000f
                                        + " av_abs_ms=" + report.getInt()/1000f + " av_peak_ms=" + report.getInt()/1000f
                                        + " av_within20=" + report.getInt() + " adjusted_frames=" + report.getInt()
                                        + (size == 36 ? " hold_limit_ms=" + report.getInt() : ""));
                            if (type == VideoWire.PIPELINE && size == 32 && report.getInt() == videoEpoch)
                                Log.i(TAG, "receiver #" + videoEpoch + " input_fps=" + report.getInt()/10f
                                        + " rendered_fps=" + report.getInt()/10f + " pending=" + report.getInt()
                                        + " tail_requests=" + report.getInt() + " projector_mode=" + report.getInt()
                                        + " audio_empty_events=" + report.getInt() + " audio_extra_ms=" + report.getInt());
                            if (type == VideoWire.PLAYBACK && size >= 28 && size <= 124 && report.getInt() == videoEpoch)
                                Log.i(TAG, "receiver #" + videoEpoch + " key_waits=" + report.getInt()
                                        + " last_key_wait_ms=" + report.getInt() + " audio_underruns=" + report.getInt()
                                        + " audio_dropped_blocks=" + report.getInt() + " audio_write_errors=" + report.getInt()
                                        + " audio_buffer_ms=" + report.getInt() + " decoder="
                                        + new String(b, 28, size - 28, StandardCharsets.UTF_8).replaceAll("[^a-zA-Z0-9._-]", "?"));
                            if (type == VideoWire.TIMING && size == 20 && report.getInt() == videoEpoch) {
                                int elapsedUs = report.getInt();
                                Log.i(TAG, "receiver #" + videoEpoch + " assembled_to_output_ms=" + elapsedUs/1000f
                                        + " rendered_callbacks=" + report.getInt() + " queue_drops=" + report.getInt()
                                        + " audio_backlog_ms=" + report.getInt());
                                // One switch per connection, only after sustained desktop decoder delay.
                                if (macPass == null && desktopCodec == CODEC_H265 && !avcOnly && resizeTo == null) {
                                    slowWindows = elapsedUs > 75000 ? slowWindows + 1 : 0;
                                    if (slowWindows >= 3) {
                                        Log.i(TAG, "slow desktop HEVC output, trying AVC");
                                        avcOnly = true;
                                        resizeTo = new int[]{streamWidth, streamHeight};
                                    }
                                }
                            }
                        }
                        continue;
                    }
                    if (type == UdpSender.READY || type == UdpSender.STOP || type == UdpSender.PATH_OK ||
                            type == UdpSender.STATS || type == UdpSender.HEALTH) {
                        synchronized (writeLock) {
                            if (socket == mine && !webLost) udpReply(type, b);
                        }
                        continue;
                    }
                    if (displayOnly && type!=KEY_FRAME && type!=SIZE && type!=TIME && type!=BYE &&
                            !(webControl() && webInputType(type)) &&
                            !(mine==touchSocket && !web && (type==IN_TOUCH || type==IN_TOUCH_MODE))) continue;
                    if (type == FILE_START && inputReceiver) fileStart(new String(b, StandardCharsets.UTF_8));
                    else if (type == FILE_DATA && inputReceiver) fileData(b);
                    else if (type == FILE_END && inputReceiver) fileEnd(true);
                    else if (type == KEYBOARD && size == 1) {
                        // The receiver's keyboard, once per connection: a Mac keyboard's Command comes as Meta
                        keyboardKind = b[0] & 0xff;
                    }
                    else if (type >= IN_MOVE) webInput(type, b, mine);
                    else if (type == KEY_FRAME) {
                        MacPass p = macPass;
                        if (p != null) p.askKeyframe.run();
                        else {
                            keyFrameWanted = true;
                            if (udp == null) receiverBehind = true;
                        }
                    }
                    else if (type == TIME && (web || inputReceiver) && size == 8) {
                        ByteBuffer reply = ByteBuffer.allocate(16).put(b).putLong(System.nanoTime() / 1000);
                        writeMessage(TIME, reply.array(), 0, 16);
                    }
                    else if (type == BYE) {
                        // Ended from the computer on purpose: not to be connected back by itself
                        if (computer) forgetAutoReceiver();
                        message(R.string.xd_wireless_closed, receiverName);
                        running = false;
                        break;
                    } else if (type == CLIPBOARD && size <= MAX_CLIPBOARD && clipboardSyncOn()) {
                        // The computer copied: to the phone, the Linux desktop and every other device (ShareHub)
                        ShareHub.Endpoint e = clipEndpoint;
                        if (e != null) ShareHub.get(context).put(new String(b, StandardCharsets.UTF_8), e);
                    } else if (type == ADDRESSES) {
                        receiverAddresses = new String(b, StandardCharsets.UTF_8).split(",");
                    } else if (type == SIZE && size >= 4) {
                        int w = ByteBuffer.wrap(b).getShort() & 0xffff;
                        int h = ByteBuffer.wrap(b, 2, 2).getShort() & 0xffff;
                        int[] wanted = web ? WebAddress.fitPage(w, h) : WebAddress.fit(w, h, wired());
                        // xdesx Receiver and the page add its density (a turned tablet, a new window): the display follows it
                        boolean denser = false;
                        if (size >= 6) {
                            int d = densityFor(ByteBuffer.wrap(b, 4, 2).getShort() & 0xffff, w, wanted[0]);
                            denser = d != receiverDensity;
                            receiverDensity = d;
                        }
                        if (wanted[0] != streamWidth || wanted[1] != streamHeight || denser) resizeTo = wanted;
                    }
                }
            } catch (SocketTimeoutException e) {
                if (running) Log.i(TAG, "receiver silent");
            } catch (IOException e) {
                if (running) Log.i(TAG, "reader: " + e);
            }
            fileEnd(false);
            // The worker must not wait for its next write: with the phone locked the display may make no more frames.
            // Only this session: the next one may already have started if the worker got here first
            closeQuietly(mine);
            synchronized (writeLock) {
                if (socket == mine && !connectionLost()) running = false;
            }
        }, "xdesk-wireless-reader").start();
    }

    private void startPings() {
        final Thread session = worker; // the next session has pings of its own
        new Thread(() -> {
            byte[] none = new byte[0];
            while (running && worker == session) {
                SystemClock.sleep(1000);
                if (SystemClock.uptimeMillis() - lastWrite < PING_AFTER_MS) continue;
                try {
                    writeMessage(PING, none, 0, 0);
                } catch (IOException e) {
                    break;
                }
            }
        }, "xdesk-wireless-ping").start();
    }

    // --- 显示器、编码、声音 ---

    private static final class NoInjector extends IOException {
        NoInjector() {
            super("no injector");
        }
    }

    /** Returns true when the injector died and a new one may continue the stream. */
    private boolean stream(int width, int height, int receiverDpi) throws IOException {
        streamWidth = width;
        streamHeight = height;
        lastConfig = null;
        avcOnly = restartEncoder = false;
        final IInjector[] got = new IInjector[1];
        final CountDownLatch connected = new CountDownLatch(1);
        final ServiceConnection connection = new ServiceConnection() {
            @Override public void onServiceConnected(ComponentName name, IBinder binder) {
                if (binder != null && binder.pingBinder()) got[0] = IInjector.Stub.asInterface(binder);
                connected.countDown();
            }
            @Override public void onServiceDisconnected(ComponentName name) { }
        };
        final Boolean[] viaShizuku = new Boolean[1];
        final CountDownLatch opened = new CountDownLatch(1);
        ui.post(() -> {
            viaShizuku[0] = AppSession.get(context).openWirelessInjector(connection);
            opened.countDown();
        });
        try {
            opened.await();
            if (viaShizuku[0] == null) throw new NoInjector();
            if (!connected.await(INJECTOR_MS, TimeUnit.MILLISECONDS) || got[0] == null) {
                final boolean shizuku = viaShizuku[0];
                ui.post(() -> AppSession.get(context).closeWirelessInjector(connection, shizuku));
                throw new NoInjector();
            }
        } catch (InterruptedException e) {
            throw new NoInjector();
        }
        IInjector i = got[0];
        final boolean[] died = new boolean[1];
        IBinder.DeathRecipient death = () -> died[0] = true;
        MediaCodec encoder = null;
        Surface input = null;
        try {
            i.asBinder().linkToDeath(death, 0);
            // Linked to xdesx: if xdesx dies, the display and the recording end with it
            i.attach(NO_EVENTS, context.getPackageName());
            // The phone's copies for the shared clipboard also while no app session has an injector (audit: a
            // receiver alone got none unless xdesx had the focus); the hub drops what it heard already
            try {
                if (!displayOnly && i.watchClipboard(true)) ShareHub.get(context).phone(i.clipboardText());
            } catch (RemoteException | RuntimeException e) {
                Log.i(TAG, "clipboard watch: " + e);
            }
            i.setEnabled(false);
            boolean encoderWired = wired();
            StartedEncoder initial = encoder(width, height, encoderWired);
            encoder = initial.codec;
            input = initial.input;
            // DISPLAY.md §4.1: 160·b·u, b from the receiver's own density and its profile
            int dpi = density(width);
            int id;
            try {
                id = i.createVirtualDisplay("xdesx wireless", width, height, dpi, input, !web && !wired() && encoderFps >= 60 ? encoderFps : 0);
            } catch (IllegalStateException e) {
                finalMessage(R.string.xd_wireless_no_display, ShellText.localize(context, String.valueOf(e.getMessage())));
                running = false;
                return false;
            }
            // A tablet or phone is touched where it shows the picture: the phone's input method opens there too, under the
            // finger, with its own languages. The session gives the policy back when it ends
            if (inputReceiver && !computer) i.setImeOnDisplay(id, true);
            imeSent = -1;
            displayId = id;
            Log.i(TAG, "display " + id + ", " + width + "x" + height + " " + dpi + " dpi, receiver " + receiverDpi + " dpi");
            synchronized (soundLock) {
                injector = i;
                if (soundToReceiver()) captureSound(i);
                setState(STREAMING);
            }
            final int shown = id;
            ui.post(() -> {
                if (listener != null) listener.onWirelessDisplay(shown);
            });
            synchronized (writeLock) { videoFormat(desktopCodec, width, height, false); }
            if(displayOnly){
                desktopFeatures();
                synchronized (writeLock) { sentInputMode = -1; sentCursor = null; }
                sendWebFullscreen();
                pointerWriter.execute(this::syncPointer);
            }else{
                sendFeatures();
                sendSettings();
            }
            while (true) {
                pump(encoder, died, id);
                int[] size = resizeTo;
                resizeTo = null;
                if (size == null || !running || died[0]) return died[0];
                if (size[0] == width && size[1] == height && encoderWired == wired() && !restartEncoder && !(desktopCodec == CODEC_H265 && avcOnly)) {
                    // Only the density (the screen's kind or size in the settings, its own density): same encoder
                    int denser = density(width);
                    if (denser != dpi) {
                        dpi = denser;
                        i.resizeVirtualDisplay(id, width, height, dpi, input);
                        Log.i(TAG, "display " + id + " now " + dpi + " dpi");
                    }
                    continue;
                }
                endCapture();
                // The display stays, with its apps: only the size changes, and the encoder that has it
                width = size[0];
                height = size[1];
                dpi = density(width);
                encoderWired = wired();
                synchronized (writeLock) { lastConfig = null; }
                restartEncoder = false;
                // A new encoder's surface gets the whole desktop at once
                pictureDueAt = 0;
                StartedEncoder replacement = encoder(width, height, encoderWired);
                MediaCodec resized = replacement.codec;
                Surface resizedInput = replacement.input;
                try {
                    i.resizeVirtualDisplay(id, width, height, dpi, resizedInput);
                } catch (RemoteException | RuntimeException e) {
                    resized.release();
                    resizedInput.release();
                    throw e;
                }
                try {
                    encoder.stop();
                } catch (IllegalStateException ignored) { }
                encoder.release();
                input.release();
                encoder = resized;
                input = resizedInput;
                streamWidth = width;
                streamHeight = height;
                Log.i(TAG, "display " + id + " now " + width + "x" + height + " " + dpi + " dpi");
                synchronized (writeLock) {
                    // A Mac passthrough has the receiver now: it gets this format when the Mac leaves (MacPass.end)
                    if (macPass == null) {
                        resetUdp();
                        videoFormat(desktopCodec, width, height, false);
                    }
                }
            }
        } catch (RemoteException e) {
            // The injector died while being set up
            return true;
        } finally {
            displayId = Display.INVALID_DISPLAY;
            endCapture();
            MacPass ending = macPass;
            if (ending != null) ending.closeLane();
            macPass = null;
            synchronized (soundLock) {
                injector = null;
                if (soundPipe != null) stopSound();
            }
            if (encoder != null) {
                try {
                    encoder.stop();
                } catch (IllegalStateException ignored) { }
                encoder.release();
            }
            if (input != null) input.release();
            try {
                i.asBinder().unlinkToDeath(death, 0);
            } catch (RuntimeException ignored) { }
            // Also when it only lost its display; a dead one just throws
            try {
                i.shutdown();
            } catch (RemoteException | RuntimeException ignored) { }
            final boolean shizuku = viaShizuku[0];
            ui.post(() -> {
                AppSession.get(context).closeWirelessInjector(connection, shizuku);
                if (listener != null) listener.onWirelessChanged();
            });
        }
    }

    /**
     * A receiver's density for the picture it is sent: it said dpi for w pixels, it gets sent pixels. A computer says
     * 160 whatever its screen, which tells nothing, so 0 (unknown).
     */
    private int densityFor(int dpi, int w, int sent) {
        if (dpi <= 0 || (computer && dpi == 160)) return 0;
        return Math.round(dpi * (float) sent / Math.max(1, w));
    }

    /** The screen's identity for ScreenProfiles while streaming, or null. */
    String screenKey() {
        if (web) return webClient != null ? ScreenProfiles.webKey(webClient) : null;
        String id = receiverId;
        return id != null ? ScreenProfiles.receiverKey(id) : null;
    }

    /** b of the screen streamed to (Sizing.densityB) for a kind from its profile. */
    float screenB(int kind) {
        return screenB(kind, streamWidth);
    }

    /** For Sizing's shell cache: changes when what screenB depends on changes (the receiver's density, the stream's width). */
    long shellStamp() {
        return ((long) receiverDensity << 32) ^ (streamWidth & 0xffffffffL);
    }

    private float screenB(int kind, int width) {
        int d = receiverDensity;
        // Unknown: as xdesx 0.5 did, an external monitor of that width (2560 wide is about 213 dpi, 1920 is 160)
        if (d <= 0) d = Math.max(120, Math.round(width * 213f / 2560f));
        int natural = inputReceiver && !computer ? Sizing.HANDHELD : Sizing.MONITOR;
        return Sizing.densityB(d, kind, natural);
    }

    /** Android density of the display: 160·b·u (R/N is 1, the receiver counted its own scaling in its density). */
    private int density(int width) {
        String key = screenKey();
        ScreenProfiles.Profile p = key != null ? ScreenProfiles.get(context).of(key) : new ScreenProfiles.Profile("");
        return Sizing.androidDensity(screenB(p.kind, width), Sizing.u(p.size), 1f);
    }

    /** The screen's kind or size changed in the settings: the display takes its new density. Any thread. */
    void sizingChanged() {
        if (running && displayId != Display.INVALID_DISPLAY) resizeTo = new int[]{streamWidth, streamHeight};
    }

    // Revoke the writer before closing its offer. Never wait here for a blocked datagram.
    private void resetUdp() {
        if (videoPump != null) {
            videoPump.shutdown();
            videoPump = null;
        }
        if (udp != null) udp.close();
        udp = null;
        retry.cancel();
        tcpNeedsKey = false;
    }

    // A verified path cannot fix a stuck codec. Retry network failures normally,
    // but wait for a new format/connection after terminal decoder starvation.
    private boolean decoderStalled;

    private void retryLater() {
        if (decoderStalled) return;
        if ((receiverCodecs & UdpSender.PROBE_CAP) != 0) retry.failed(SystemClock.uptimeMillis());
        else udpDisabled = true;
    }

    private boolean supportsIdleAndDirectUdp() {
        return advancedVideo() && (receiverOptions & VideoWire.DIRECT_UDP) != 0
                && (receiverCodecs & UdpSender.PROBE_CAP) != 0;
    }

    private void requestVideoKey() {
        MacPass p = macPass;
        if (p != null) {
            // Never call a Mac session back under writeLock.
            ui.post(() -> { if (p.alive()) p.askKeyframe.run(); });
        } else {
            lastSyncRequest = 0;
            keyFrameWanted = true;
        }
    }

    private boolean moonlightEnabled() {
        return moonlightProfile.allowed(SystemClock.uptimeMillis()) && supportsIdleAndDirectUdp() && (receiverOptions & VideoWire.MOONLIGHT) != 0 && Moonlight.AVAILABLE;
    }

    private void offerUdp() throws IOException {
        if (macPass != null && !supportsIdleAndDirectUdp()) return;
        if (web || wired() || webLost || udpDisabled || decoderStalled || udp != null ||
                (receiverCodecs & UdpSender.CAPABILITY) == 0) return;
        retry.cancel();
        try {
            udp = new UdpSender(UdpSender.bind(socket), ++udpOffer, SystemClock.uptimeMillis());
        } catch (IOException | RuntimeException e) {
            retryLater();
            Log.i(TAG, "UDP unavailable: " + e);
            return;
        }
        byte[] offer = udp.offer();
        if ((receiverCodecs & UdpSender.PROBE_CAP) != 0) udp.probeMode();
        if ((receiverOptions & VideoWire.EXTENDED_PROBE) != 0) udp.extendedProbe();
        if (moonlightEnabled()) udp.enableMoonlight();
        int type = udp.moonlight() ? VideoWire.MOONLIGHT_PROBE : udp.probing() ? UdpSender.PROBE : UdpSender.OPEN;
        writeMessage(type, offer, 0, offer.length);
    }

    private void fallbackUdp(boolean notify) throws IOException {
        byte[] stop = udp.stop();
        long now = SystemClock.uptimeMillis();
        boolean probing = udp.probing();
        if (udp.stable(now)) {
            retry.reset();
            if (udp.moonlight()) moonlightProfile.reset();
        }
        if (udp.moonlight() && !decoderStalled) moonlightProfile.failed(now, udp.awaitingKey());
        Log.i(TAG, "UDP stop #" + ByteBuffer.wrap(stop).getInt() + " phase=" + udp.phase()
                + " moonlight=" + udp.moonlight() + " cooldown=" + !moonlightProfile.allowed(now));
        resetUdp();
        retryLater();
        if (!probing) {
            tcpNeedsKey = true;
            if (macPass != null) macPass.nextRefresh = SystemClock.uptimeMillis() + 600;
            requestVideoKey();
        }
        if (notify) writeMessage(UdpSender.STOP, stop, 0, stop.length);
        Log.i(TAG, probing ? "UDP probe failed, TCP continues" : "UDP stopped, resuming TCP at key frame");
    }

    private void udpReply(int type, byte[] reply) throws IOException {
        if (type == UdpSender.STATS) {
            if (reply.length > 16 && reply.length <= 80) {
                ByteBuffer b = ByteBuffer.wrap(reply);
                int id = b.getInt();
                Log.i(TAG, "receiver " + (id == 0 ? "TCP" : "UDP #" + id) + " fps=" + b.getInt()/10f
                        + " decode avg=" + b.getInt()/1000f + "ms max=" + b.getInt()/1000f
                        + "ms version=" + new String(reply, 16, reply.length - 16, StandardCharsets.UTF_8).replaceAll("[^a-zA-Z0-9._-]", "?"));
            }
            return;
        }
        if (udp == null || !udp.matches(reply)) return;
        if (type == UdpSender.HEALTH) {
            if (reply.length == 28 && udp.ready()) {
                ByteBuffer b = ByteBuffer.wrap(reply);
                int id = b.getInt(), reason = b.getInt(), frames = b.getInt(), repaired = b.getInt();
                int gaps = b.getInt(), rejected = b.getInt(), skipped = b.getInt();
                Log.i(TAG, "UDP #" + id + " reason=" + reason + " frames=" + frames + " repaired=" + repaired
                        + " gaps=" + gaps + " decoderRejects=" + rejected + " skipped=" + skipped);
                if (reason == VideoWire.DECODER_STALL && advancedVideo()) {
                    decoderStalled = true;
                    retry.cancel();
                    Log.w(TAG, "decoder stalled, holding TCP until next video format");
                }
                if (rejected >= 2 || gaps >= 3) receiverBehind = true;
            }
            return;
        }
        if (type == UdpSender.STOP) {
            if (reply.length == 4) fallbackUdp(udp.probing());
            return;
        }
        if (udp.ready() || (type == UdpSender.READY && udp.connected())) return;
        try {
            long now = SystemClock.uptimeMillis();
            if (type == UdpSender.PATH_OK) {
                if (udp.verify(reply, now)) requestVideoKey();
                return;
            } else if (!udp.accept(reply, now)) {
                fallbackUdp(true);
                return;
            }
            if (udp.ready()) {
                lastSyncRequest = 0;
                keyFrameWanted = true;
                Log.i(TAG, "UDP video ready #" + ByteBuffer.wrap(reply).getInt());
            }
            return;
        } catch (IOException | RuntimeException e) {
            Log.i(TAG, "UDP connect: " + e);
        }
        if (udp != null) fallbackUdp(true);
    }

    // The producer orders format, START and queued frames under writeLock.
    private void sendDesktopFrame(byte[] head, ByteBuffer data, long pts, int flags) throws IOException {
        if ((flags & 1) != 0) {
            resetUdp();
            tcpFrame(head, data);
            offerUdp();
            return;
        }
        boolean key = (flags & 2) != 0;
        if (key) pictureDueAt = 0;
        if (key && advancedVideo() && desktopCodec == CODEC_H265 && firstOutputDeadline == 0)
            firstOutputDeadline = SystemClock.uptimeMillis() + 3500;
        if (web && rtcFrame(head, data, pts, key)) return;
        sendPicture(head, data, pts, flags);
    }

    private static final long RTC_RETRY_MS = 30000;
    private long rtcRetryAt, rtcRetryMs;

    /** Under writeLock. False while the frame has to go over the WebSocket. */
    private boolean rtcFrame(byte[] head, ByteBuffer data, long pts, boolean key) throws IOException {
        boolean hevc = desktopCodec == CODEC_H265;
        if (rtc != null && rtcHevc != hevc) {
            closeRtc();
            rtcWanted = true;
        }
        if (rtcRetryAt > 0 && SystemClock.uptimeMillis() >= rtcRetryAt) rtcWanted = true;
        if (rtcWanted) {
            rtcWanted = false;
            rtcRetryAt = 0;
            rtcHevc = hevc;
            rtc = WebRtcVideo.open(socket.getLocalAddress().getHostAddress(), hevc);
            String offer = rtc == null ? null : rtc.offer();
            if (offer != null) webSocket.sendText("{\"rtc\":" + org.json.JSONObject.quote(offer) + "}");
            else closeRtc();
        }
        pollRtc();
        if (rtc == null || !rtcLive && !(key && rtcOpen)) return false;
        if (!rtcLive) Log.i(TAG, "web video over WebRTC");
        rtcLive = true;
        if (!rtc.send(key ? lastConfig : null, data, pts)) {
            rtcFailed("send");
            return false;
        }
        // The page learns over the WebSocket what to expect: it notices when nothing of it arrives
        head[8] |= 4;
        writeMessage(VIDEO_FRAME, head, ByteBuffer.allocate(0), 0);
        return true;
    }

    /** Under writeLock, also between frames: a browser that lost one may ask while nothing moves on the desktop. */
    private void pollRtc() {
        if (rtc == null) return;
        int state = rtc.state();
        if ((state & WebRtcVideo.CLOSED) != 0) {
            rtcFailed("connection");
            return;
        }
        boolean open = (state & WebRtcVideo.OPEN) != 0;
        // The move to WebRTC starts with a key frame
        if ((state & WebRtcVideo.KEY) != 0 || open && !rtcOpen) keyFrameWanted = true;
        rtcOpen = open;
    }

    private void rtcFailed(String why) {
        Log.i(TAG, "WebRTC ended: " + why + (rtcLive ? ", back to TCP" : ""));
        if (rtcLive) {
            tcpNeedsKey = true;
            keyFrameWanted = true;
            lastSyncRequest = 0;
            pictureDueAt = SystemClock.uptimeMillis() + PICTURE_WAIT_MS;
            // It did work here: once more later, each time after twice as long
            rtcRetryAt = SystemClock.uptimeMillis() + rtcRetryMs;
            rtcRetryMs *= 2;
        }
        closeRtc();
    }

    private void closeRtc() {
        if (rtc != null) rtc.close();
        rtc = null;
        rtcLive = rtcOpen = false;
    }

    /** A text message of the page during the stream: its answer to the offer, or how WebRTC does there. */
    private void webText(WebSocket from, String text) {
        String said;
        try {
            org.json.JSONObject message = new org.json.JSONObject(text);
            if ("returnWindow".equals(message.optString("action"))) {
                if (displayOnly && webControl() && webSocket == from && webFullscreen && !webLost) {
                    ui.post(() -> {
                        // A queued request must not outlive control permission or the browser connection.
                        if (running && displayOnly && webControl() && webSocket == from && !webLost &&
                                webFullscreen && webReturnWindow != null) webReturnWindow.run();
                    });
                }
                return;
            }
            said = message.optString("rtc");
        } catch (org.json.JSONException e) {
            return;
        }
        synchronized (writeLock) {
            if (webSocket != from || rtc == null) return;
            if (said.equals("slow")) receiverBehind = true;
            else if (said.equals("stop")) rtcFailed("the browser");
            else if (said.startsWith("v=0") && !rtc.answer(said)) rtcFailed("answer");
        }
    }

    private void logFrameRates(long now) {
        long elapsed = now - rateStartMs;
        if (rateStartMs == 0 || elapsed < 2000 || !advancedVideo()) return;
        VideoPump.Stats stats = videoPump == null ? null : videoPump.drain();
        if (stats != null) {
            udpPictures = stats.sent;
            sendPeakNs = Math.max(sendPeakNs, stats.sendNs);
        }
        Log.i(TAG, "sender #" + videoEpoch + (macPass == null ? " desktop" : " Mac direct")
                + " offered_fps=" + Math.round(submittedPictures * 10000.0 / elapsed) / 10f
                + " sent_fps=" + Math.round((udpPictures + tcpPictures) * 10000.0 / elapsed) / 10f
                + " udp_frames=" + udpPictures + " tcp_frames=" + tcpPictures
                + " send_peak_ms=" + sendPeakNs / 1e6
                + (stats == null ? "" : " queue_peak_ms=" + stats.waitNs / 1e6
                + " queue_max=" + stats.depth + " unsent=" + stats.dropped));
        rateStartMs = now;
        submittedPictures = udpPictures = tcpPictures = 0;
        sendPeakNs = 0;
    }

    // TCP warm-up keeps the existing order. Once active, no UDP video I/O, FEC
    // or encryption can hold the audio/cursor lock or stall the Mac reader.
    private void sendPicture(byte[] head, ByteBuffer data, long pts, int flags) throws IOException {
        boolean key = (flags & 2) != 0;
        long now = SystemClock.uptimeMillis();
        submittedPictures++;
        long startedNs = System.nanoTime();
        if (udp == null && !tcpNeedsKey && retry.due(now)) offerUdp();
        if (udp != null && udp.startOnKey(key, now)) {
            byte[] id = udp.stop();
            writeMessage(UdpSender.START, id, 0, id.length);
            if (udp == null) return;
            Log.i(TAG, "UDP video ready #" + ByteBuffer.wrap(id).getInt() +
                    (macPass == null ? " desktop" : " Mac direct") + " epoch=" + videoEpoch
                    + (udp.moonlight() ? " Moonlight RTP/RS" : " Xdesx RTP/XOR"));
        }
        checkVideoWriter();
        if (udp != null && !udp.probing()) {
            if (!udp.ready()) return;
            if (videoPump == null) {
                videoPump = new VideoPump(udp, advancedVideo() ? videoWire : null,
                        macPass == null ? encoderFps : receiverFps);
                videoPump.start();
            }
            videoPump.offer(data, pts, flags);
            return;
        }
        if (tcpNeedsKey && !key) return;
        data = videoPayload(data, pts, flags);
        tcpNeedsKey = false;
        writeMessage(VIDEO_FRAME, head, data, data.remaining());
        if (!webLost) {
            tcpPictures++;
            sendPeakNs = Math.max(sendPeakNs, System.nanoTime() - startedNs);
        }
    }

    // Check on incoming pictures as well as on quiet streams (the encoder pump).
    private void checkVideoWriter() throws IOException {
        if (videoPump != null && videoPump.failure != null) {
            Log.i(TAG, "UDP writer failed: " + videoPump.failure);
            fallbackUdp(true);
        }
    }

    private long lastBitrateCheck;

    private void adjustBitrate(MediaCodec encoder) {
        double busy = writeNanos.getAndSet(0) / 1e9;
        boolean behind = receiverBehind;
        receiverBehind = false;
        if (wired() || webLost) return;
        int next = currentBitrate;
        if (behind || busy > 0.45) {
            next = Math.max(MIN_BITRATE, currentBitrate * 7 / 10);
            calmSeconds = 0;
        } else if (busy < 0.15 && ++calmSeconds >= CALM_SECONDS_TO_RISE) {
            next = (int) Math.min(fullBitrate, currentBitrate * 115L / 100);
            calmSeconds = 0;
        }
        if (next == currentBitrate) return;
        currentBitrate = next;
        Log.i(TAG, "bit rate " + next);
        Bundle b = new Bundle();
        b.putInt(MediaCodec.PARAMETER_KEY_VIDEO_BITRATE, next);
        encoder.setParameters(b);
    }

    private void pump(MediaCodec encoder, boolean[] died, int id) throws IOException {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        android.hardware.display.DisplayManager dm = context.getSystemService(android.hardware.display.DisplayManager.class);
        long checked = SystemClock.uptimeMillis();
        boolean suspended = false;
        while (running && !died[0] && resizeTo == null) {
            // The encoder rests while nobody can receive (a receiver dropped, DISPLAY.md §5.4: it starts again from the
            // key frame restartStream asks for) or while a Mac passthrough sends the picture itself (MacPass)
            boolean rest = webLost || macPass != null;
            if (rest != suspended) {
                suspended = rest;
                Bundle sb = new Bundle();
                sb.putInt(MediaCodec.PARAMETER_KEY_SUSPEND, rest ? 1 : 0);
                encoder.setParameters(sb);
            }
            // The injector may be alive with its display gone, as when its session was ended: treat it as dead
            if (SystemClock.uptimeMillis() - checked > 1000) {
                checked = SystemClock.uptimeMillis();
                if (dm.getDisplay(id) == null) {
                    Log.i(TAG, "display " + id + " is gone");
                    died[0] = true;
                    break;
                }
            }
            if (!rest && SystemClock.uptimeMillis() - lastBitrateCheck >= 1000) {
                lastBitrateCheck = SystemClock.uptimeMillis();
                adjustBitrate(encoder);
            }
            if (webLost && SystemClock.uptimeMillis() > graceUntil) {
                Log.i(TAG, "browser did not come back");
                running = false;
                break;
            }
            synchronized (writeLock) {
                long now = SystemClock.uptimeMillis();
                checkVideoWriter();
                pollRtc();
                if (videoPump != null) {
                    if (videoPump.refreshDue(System.nanoTime())) {
                        receiverBehind = true;
                        requestVideoKey();
                    }
                    if (!rest) writeNanos.addAndGet(videoPump.takeBusy());
                }
                logFrameRates(now);
                if (firstOutputDeadline > 0 && now >= firstOutputDeadline) {
                    Log.w(TAG, "first output timed out, epoch=" + videoEpoch);
                    outputStatus(videoEpoch, false);
                }
                MacPass pass = macPass;
                if (pass != null && pass.alive() && pass.keySent && (!pass.confirmed || tcpNeedsKey) && now >= pass.nextRefresh) {
                    pass.nextRefresh = now + 600;
                    requestVideoKey();
                }
                if (udp != null && udp.expired(now)) fallbackUdp(true);
                // The encoder pump is alive even for a motionless Mac desktop.
                if (udp != null && udp.probing()) {
                    try { udp.retryCookie(now); }
                    catch (IOException | RuntimeException e) { fallbackUdp(true); }
                    if (udp != null && udp.refreshDue(now)) requestVideoKey();
                }
                if (udp == null && !tcpNeedsKey && retry.due(now)
                        && (pass == null || (pass.alive() && pass.keySent))) offerUdp();
                if (pass != null && pass.alive() && pass.keySent && (pass.confirmed() || moonlightEnabled())
                        && supportsIdleAndDirectUdp() && !pass.offered) {
                    pass.offered = true;
                    offerUdp();
                }
                if (videoPump != null && supportsIdleAndDirectUdp())
                    videoPump.pulse(System.nanoTime() / 1_000_000L);
            }
            if (!rest && keyFrameWanted && SystemClock.uptimeMillis() - lastSyncRequest >= (udp == null && !rtcLive ? 1000 : 150)) {
                keyFrameWanted = false;
                lastSyncRequest = SystemClock.uptimeMillis();
                Bundle b = new Bundle();
                b.putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0);
                encoder.setParameters(b);
            }
            long due = pictureDueAt;
            if (!rest && due > 0 && SystemClock.uptimeMillis() >= due) {
                Log.i(TAG, "nothing moves and the new connection has no picture: new encoder");
                pictureDueAt = 0;
                restartEncoder = true;
                if (resizeTo == null) resizeTo = new int[]{streamWidth, streamHeight};
                break;
            }
            int index = encoder.dequeueOutputBuffer(info, rest && !supportsIdleAndDirectUdp() ? 40_000 : 16_000);
            if (index < 0) continue;
            try {
                if (info.size > 0) {
                    ByteBuffer data = encoder.getOutputBuffer(index);
                    data.position(info.offset);
                    data.limit(info.offset + info.size);
                    if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) {
                        byte[] config = new byte[info.size];
                        data.duplicate().get(config);
                        lastConfig = config;
                    }
                    int flags = ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0 ? 1 : 0)
                        | ((info.flags & MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0 ? 2 : 0);
                    if ((flags & 1) == 0 && (captureMovie != null || captureStill != null) &&
                            !restartEncoder && macPass == null && !webLost && running)
                        captureFrame(encoder, data, info.presentationTimeUs, (flags & 2) != 0);
                    byte[] head = ByteBuffer.allocate(9).putLong(info.presentationTimeUs).put((byte) flags).array();
                    synchronized (writeLock) {
                        if (!restartEncoder && macPass == null && !webLost) sendDesktopFrame(head, data, info.presentationTimeUs, flags);
                    }
                }
            } finally {
                encoder.releaseOutputBuffer(index, false);
            }
        }
    }

    private static final class StartedEncoder {
        final MediaCodec codec;
        final Surface input;
        StartedEncoder(MediaCodec codec, Surface input) { this.codec = codec; this.input = input; }
    }

    /** Include surface creation and start in the fallback boundary. Some codecs reject a mode only at start. */
    private StartedEncoder encoder(int w, int h, boolean wired) throws IOException {
        int target = wired ? WIRED_FPS : (!web && Build.VERSION.SDK_INT >= 34 ? receiverFps : 60);
        boolean hevc = web ? webHevc
            : advancedVideo() && !displayOnly && !wired && (receiverCodecs & CODECS_H265) != 0;
        if (hevc && !avcOnly) {
            try {
                return encoderAt(w, h, target, true);
            } catch (IOException | RuntimeException e) {
                Log.i(TAG, "HEVC unavailable, trying AVC: " + e);
                avcOnly = true;
            }
        }
        if (target > 60) {
            try {
                return encoderAt(w, h, target, false);
            } catch (RuntimeException e) {
                Log.i(TAG, "no " + target + " fps at " + w + "x" + h + ": " + e);
            }
        }
        return encoderAt(w, h, 60, false);
    }

    private StartedEncoder encoderAt(int w, int h, int fps, boolean hevc) throws IOException {
        String mime = hevc ? MediaFormat.MIMETYPE_VIDEO_HEVC : MediaFormat.MIMETYPE_VIDEO_AVC;
        MediaFormat f = MediaFormat.createVideoFormat(mime, w, h);
        f.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
        long rate = (long) (web ? BITRATE_1080P_WEB : BITRATE_1080P) * w * h / (1920L * 1080L);
        if (!wired() && fps > 60) rate = rate * fps / 60;
        fullBitrate = (int) Math.max(MIN_BITRATE, rate);
        currentBitrate = fullBitrate;
        calmSeconds = 0;
        f.setInteger(MediaFormat.KEY_BIT_RATE, fullBitrate);
        f.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
        // Nothing is lost over a browser's TCP, where a key frame is only a burst that holds up the next pictures. It asks
        // for one when it needs it. Not with H.264: the page may play that with MSE, which drops old video up to a key frame
        f.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, web && hevc ? 3600 : 10);
        // The receiver would otherwise keep an old picture until something moves
        f.setLong(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, 100_000);
        f.setFloat("max-fps-to-encoder", fps);
        f.setInteger(MediaFormat.KEY_PRIORITY, 0);
        f.setInteger(MediaFormat.KEY_LATENCY, 1);
        // B-frames make the decoder hold frames back to reorder them
        f.setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0);
        // Qualcomm's low latency mode; other vendors ignore the key
        f.setInteger("vendor.qti-ext-enc-low-latency.enable", 1);
        MediaCodec c = MediaCodec.createEncoderByType(mime);
        Surface surface = null;
        try {
            if (hevc && !c.getCodecInfo().isHardwareAccelerated()) throw new IllegalArgumentException("software HEVC");
            if ((hevc || fps > 60) && !wired() && !c.getCodecInfo().getCapabilitiesForType(mime)
                    .getVideoCapabilities().areSizeAndRateSupported(w, h, fps)) {
                throw new IllegalArgumentException("encoder rate unsupported");
            }
            c.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            surface = c.createInputSurface();
            c.start();
            encoderFps = fps;
            desktopCodec = hevc ? CODEC_H265 : CODEC_H264;
            Log.i(TAG, mime + " target " + w + "x" + h + " fps=" + fps + " bitrate=" + fullBitrate);
        } catch (RuntimeException e) {
            c.release();
            if (surface != null) surface.release();
            throw e;
        }
        return new StartedEncoder(c, surface);
    }

    // Published only after capability negotiation and AUDIO_FORMAT on this socket.
    // The capture thread is the sole encoder and lane writer. Linux only supplies PCM.
    private final class DesktopSound {
        final ParcelFileDescriptor route;
        final Socket peer = socket;
        final int epoch = videoEpoch;
        final LinuxPcm pcm = new LinuxPcm();
        final AudioLane.Sender lane;
        long nextLog;
        int resumes, failures;

        DesktopSound(ParcelFileDescriptor route) throws IOException {
            this.route = route;
            lane = new AudioLane.Sender(peer, videoWire, epoch);
        }

        boolean active() {
            return desktopSound == this && peer == socket && epoch == videoEpoch
                    && route == soundPipe && formattedSound == route && !webLost && macPass == null
                    && running && linuxCap && !pcm.closed();
        }

        void send(byte[] encoded, int bytes, boolean mapped, long nowUs) throws IOException {
            if (!active()) return;
            // UDP redundancy retains the preceding Opus packet past the encoder's next call.
            byte[] data = java.util.Arrays.copyOf(encoded, bytes);
            byte[] header = lane.send(data, mapped ? pcm.startUs : nowUs, mapped);
            if (header != null) {
                synchronized (writeLock) {
                    if (!active()) return;
                    writeMessage(VideoWire.LINUX_AUDIO, header, ByteBuffer.wrap(data), bytes);
                }
            }
            if (nowUs >= nextLog || resumes != lane.resumes || failures != lane.failures) {
                resumes = lane.resumes;
                failures = lane.failures;
                nextLog = nowUs + 5_000_000L;
                Log.i(TAG, "Desktop Opus #" + epoch + " linux_direct=" + mapped
                        + " udp_sent=" + lane.sent + " recovered=" + lane.recovered + " gaps=" + lane.gaps
                        + " fallbacks=" + failures + " resumes=" + resumes + " short_reads=" + pcm.shortReads);
            }
        }
    }

    private void closeDesktopSound() {
        DesktopSound old = desktopSound;
        desktopSound = null;
        if (old != null) {
            old.pcm.close();
            old.lane.close();
        }
    }

    private DesktopSound desktopRoute(ParcelFileDescriptor route, boolean compress) {
        DesktopSound current = desktopSound;
        if (compress && current != null && current.active()) return current;
        if (current == null && (!compress || !linuxCap || macPass != null)) return null;
        synchronized (writeLock) {
            if (soundPipe != route) return null;
            closeDesktopSound();
            if (!compress || !linuxCap || macPass != null || formattedSound != route
                    || webLost || socket == null || videoEpoch == 0 || !advancedVideo()) return null;
            try {
                return desktopSound = new DesktopSound(route);
            } catch (IOException unavailable) {
                linuxCap = false;
                Log.w(TAG, "using normal desktop sound", unavailable);
                return null;
            }
        }
    }

    // Under writeLock, before the next audio payload on this connection.
    private void announceSound(ParcelFileDescriptor route) throws IOException {
        byte[] format = ByteBuffer.allocate(6).putInt(OutputCapture.RATE).put((byte)2).put((byte)1).array();
        writeMessage(AUDIO_FORMAT, format, 0, format.length);
        formattedSound = route;
    }

    /** The phone's sound output into AUDIO_DATA, sets soundPipe; under soundLock. Without it the picture still goes, and sound stays on the phone. */
    private void captureSound(IInjector i) {
        final ParcelFileDescriptor pfd;
        try {
            pfd = i.captureOutput();
        } catch (RemoteException | RuntimeException e) {
            Log.w(TAG, "no sound capture", e);
            message(R.string.xd_wireless_no_sound, ShellText.localize(context, String.valueOf(e.getMessage())));
            return;
        }
        soundPipe = pfd;
        soundCaptured = true;
        new Thread(() -> {
            try { android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_AUDIO); }
            catch (RuntimeException ignored) { }
            byte[] buf = new byte[OutputCapture.CHUNK], packet = new byte[256];
            AudioPacer pacer = new AudioPacer();
            Moonlight.AudioEncoder opus = null;
            boolean opusFailed = false;
            try (DataInputStream in = new DataInputStream(new FileInputStream(pfd.getFileDescriptor()))) {
                // Again after the sound came back from the phone: the receiver starts a new player
                synchronized (writeLock) {
                    if (soundPipe != pfd) return;
                    announceSound(pfd);
                }
                while (running && soundPipe == pfd) {
                    boolean compress = !opusFailed && !web && !wired() && advancedVideo()
                            && (receiverOptions & VideoWire.OPUS_CAP) != 0 && Moonlight.AVAILABLE;
                    int n;
                    if (compress) {
                        n = Moonlight.PCM_BYTES;
                        in.readFully(buf, 0, n);
                        // Smooth close-together reads without sleeping under the TCP lock.
                        pacer.pace();
                    } else {
                        n = in.read(buf);
                        if (n < 0) break;
                        // Pipe reads can split a 16-bit stereo sample.
                        int tail = (4 - n % 4) % 4;
                        if (tail != 0) {
                            in.readFully(buf, n, tail);
                            n += tail;
                        }
                    }
                    if (soundPipe != pfd) break;
                    if (forwardingSound()) continue; // Drain capture for an immediate route change.
                    DesktopSound desktop = desktopRoute(pfd, compress);
                    long nowUs = System.nanoTime() / 1000;
                    boolean mapped = desktop != null && desktop.pcm.mix(buf, nowUs, SoundCover.covered());
                    CaptureQueue<MediaFormat> movie = captureMovie;
                    if (movie != null) movie.pcm(pfd, buf, n, nowUs);
                    byte[] head = ByteBuffer.allocate(8).putLong(nowUs).array();
                    if (compress) {
                        try {
                            if (opus == null) {
                                opus = new Moonlight.AudioEncoder();
                                Log.i(TAG, "Moonlight Opus stereo 48 kHz 5 ms");
                            }
                            int bytes = opus.encode(buf, packet);
                            if (bytes > 0) {
                                if (desktop != null) {
                                    desktop.send(packet, bytes, mapped, nowUs);
                                    continue;
                                }
                                synchronized (writeLock) {
                                    if ((receiverOptions & VideoWire.OPUS_CAP) != 0 && advancedVideo() && !web) {
                                        writeMessage(VideoWire.OPUS, head, ByteBuffer.wrap(packet, 0, bytes), bytes);
                                        continue;
                                    }
                                }
                            } else opusFailed = true;
                        } catch (RuntimeException | LinkageError failure) {
                            opusFailed = true;
                            Log.w(TAG, "Opus unavailable, using PCM", failure);
                        }
                    }
                    writeMessage(AUDIO_DATA, head, ByteBuffer.wrap(buf, 0, n), n);
                }
            } catch (IOException e) {
                Log.i(TAG, "sound: " + e.getMessage());
            } finally {
                synchronized (writeLock) {
                    if (formattedSound == pfd) formattedSound = null;
                    if (desktopSound != null && desktopSound.route == pfd) closeDesktopSound();
                }
                endCaptureSound(pfd);
                if (opus != null) opus.close();
            }
        }, "xdesk-wireless-sound").start();
        ui.post(() -> {
            if (listener != null) listener.onWirelessChanged();
        });
    }

    /** Under soundLock. Closing xdesx's end makes the injector stop recording, and the system plays on the phone again. */
    private void stopSound() {
        ParcelFileDescriptor pfd = soundPipe;
        soundPipe = null;
        formattedSound = null;
        endCaptureSound(pfd);
        synchronized (writeLock) { closeDesktopSound(); }
        MacPass pass = macPass;
        if (pass != null) pass.closeLane();
        soundCaptured = false;
        if (pfd != null) closeQuietly(pfd);
        ui.post(() -> {
            if (listener != null) listener.onWirelessChanged();
        });
    }

    /** The injector only needs xdesx's binder to notice xdesx dying; it sends nothing here. */
    static final IInjectorListener NO_EVENTS = new NoEvents();
    static class NoEvents extends IInjectorListener.Stub {
        @Override public void onCursor(int x, int y) { }
        @Override public void onForwarding(boolean on, int deviceCount) { }
        @Override public void onMessage(String message) { }
        @Override public void onAppInSession(boolean inSession) { }
        @Override public void onButtonUp() { }
        @Override public void onTopApp(String packageName) { }
        @Override public void onFingers(float[] x, float[] y) { }
        @Override public void onEdgePush(int edge, int dx, int dy, boolean held, int x, int y, boolean left) { } // empty on purpose: this injector never moves a pointer, only the app session's does
        @Override public void onReturnToWindow(int window) {}
        @Override public void onFullscreenSecure(int window, boolean secure) {}
        @Override public void onGameMode(boolean on) { }  // game passthrough belongs to the app session
        @Override public void onClipboard(String text) {
            ShareHub h = ShareHub.peek();
            if (h != null) h.phone(text);
        }
    }

    private static void closeQuietly(java.io.Closeable c) {
        if (c == null) return;
        try {
            c.close();
        } catch (IOException ignored) { }
    }

    // --- Mac passthrough (DISPLAY.md §3.0, §3.4) ---
    // Forward compressed Mac frames on verified UDP or TCP. The receiver draws the cursor. Native sharing requires
    // extended formats and a matching output acknowledgement before the phone releases its decoder.

    private static final int CODECS_H265 = 0x02, CODECS_PASSTHROUGH = 0x04;
    private static final int CODEC_H265 = 0x68323635, CURSOR_SHAPE = 16, CURSOR_POSITION = 17;
    /** The codecs byte of the receiver's WELCOME, and the size it asked for (after WebAddress.fit). */
    private volatile int receiverCodecs;
    private volatile int[] receiverSize;
    /** The Mac passthrough that has the receiver's picture now; changed under writeLock. */
    private volatile MacPass macPass;

    /** For MacClient: a passthrough to the receiver of a display, when it is this one's and the receiver takes it. */
    static com.termux.x11.mac.Passthrough.Provider macPassthrough(Context c) {
        final Context app = c.getApplicationContext();
        return (display, ask) -> get(app).openMacPass(display, ask);
    }

    private boolean takesPassthrough() {
        return !web && (receiverCodecs & (CODECS_H265 | CODECS_PASSTHROUGH)) == (CODECS_H265 | CODECS_PASSTHROUGH);
    }

    private com.termux.x11.mac.Passthrough openMacPass(int display, Runnable ask) {
        if (display == Display.INVALID_DISPLAY || display != displayId || state != STREAMING || !takesPassthrough()) return null;
        MacPass p = new MacPass(ask, CODEC_H265);
        synchronized (writeLock) {
            MacPass old = macPass;
            if (old != null) { old.dead = true; old.closeLane(); }
            resetUdp();
            macPass = p;
            endCapture();
        }
        return p;
    }

    boolean fitsMacPicture(int w, int h) {
        int[] r = receiverSize;
        return w > 0 && h > 0 && r != null && Math.max(w, h) <= Math.max(r[0], r[1])
                && Math.min(w, h) <= Math.min(r[0], r[1]);
    }

    boolean canForward(boolean hevc) {
        return advancedVideo() && state == STREAMING && !webLost && running && (!hevc || takesPassthrough());
    }

    com.termux.x11.mac.Passthrough openNativeMac(int display, boolean hevc, Runnable ask) {
        synchronized (writeLock) {
            if (display != displayId || display < 0 || restartEncoder || resizeTo != null || !advancedVideo() || state != STREAMING ||
                    !running || webLost || macPass != null || lastConfig == null ||
                    (hevc && !takesPassthrough())) return null;
            resetUdp();
            macPass = new MacPass(ask, hevc ? CODEC_H265 : CODEC_H264);
            endCapture();
            return macPass;
        }
    }

    int cursorEpoch(int display) {
        return displayOnly && display > 0 && displayId == display && running && state == STREAMING &&
                !webLost && macPass == null && advancedVideo() && (receiverOptions & VideoWire.DESKTOP_CURSOR) != 0
                ? videoEpoch : 0;
    }

    boolean desktopCursor(int display, int epoch, byte[] png, int width, int height, int hx, int hy,
                          float x, float y, boolean visible) {
        synchronized (writeLock) {
            if (epoch == 0 || epoch != cursorEpoch(display) || streamWidth <= 0) return false;
            try {
                if (png != null) {
                    float scale = 1f / streamWidth;
                    byte[] shape = ByteBuffer.allocate(8).putShort(fraction(width * scale)).putShort(fraction(height * scale))
                            .putShort(fraction(hx * scale)).putShort(fraction(hy * scale)).array();
                    writeMessage(CURSOR_SHAPE, shape, ByteBuffer.wrap(png), png.length);
                }
                byte[] pos = ByteBuffer.allocate(5).putShort(fraction(x)).putShort(fraction(y))
                        .put((byte)(visible ? 1 : 0)).array();
                writeMessage(CURSOR_POSITION, pos, 0, pos.length);
                return true;
            } catch (IOException e) {
                Log.w(TAG, "desktop cursor: " + e);
                return false;
            }
        }
    }

    private static short fraction(float f) {
        return (short) Math.round(Math.max(0f, Math.min(1f, f)) * 65535f);
    }

    private final class MacPass implements com.termux.x11.mac.Passthrough {
        final Runnable askKeyframe;
        volatile boolean dead;
        /** Under writeLock, track the format and the first keyframe for this owner. */
        private boolean formatSent, keySent, offered;
        private long nextRefresh;

        final int codec;
        volatile boolean confirmed;
        @Override public boolean confirmed() { return confirmed && alive(); }

        private volatile long lastAudioNs;
        private boolean takesAudio() {
            ParcelFileDescriptor route = soundPipe;
            return route != null && route == formattedSound && confirmed() && advancedVideo()
                    && (receiverOptions & VideoWire.MAC_AUDIO_CAP) != 0;
        }

        @Override public boolean directSound() {
            long last = lastAudioNs;
            return last != 0 && System.nanoTime() - last < 200_000_000L && takesAudio();
        }

        private volatile AudioLane.Sender lane;
        private long nextLaneLog;
        private boolean fallbackLogged;
        private void closeLane() {
            AudioLane.Sender previous = lane;
            lane = null;
            lastAudioNs = 0;
            if (previous != null) previous.close();
        }

        @Override public boolean audio(byte[] au, long startUs, boolean mapped) {
            if (au.length == 0 || au.length > VideoWire.MAX_MAC_AU || !takesAudio()) return false;
            if (lastAudioNs == 0) {
                synchronized (writeLock) {
                    if (!takesAudio()) return false;
                    closeLane();
                    fallbackLogged = false;
                    nextLaneLog = 0;
                    Log.i(TAG, "Mac AAC-ELD direct #" + videoEpoch);
                    if ((receiverOptions & VideoWire.AUDIO_UDP_CAP) != 0 && !wired()) {
                        try { lane = new AudioLane.Sender(socket, videoWire, videoEpoch); }
                        catch (IOException unavailable) { Log.i(TAG, "using TCP audio"); }
                    }
                }
            }
            // In steady state the audio thread never takes the video/control writer lock.
            AudioLane.Sender current = lane;
            byte[] head = current == null ? ByteBuffer.allocate(13).putInt(videoEpoch).putLong(startUs)
                    .put((byte)(mapped ? 1 : 0)).array() : current.send(au, startUs, mapped);
            if (head == null) {
                if (lane != current || !takesAudio()) return false;
                lastAudioNs = System.nanoTime();
                if (fallbackLogged) {
                    Log.i(TAG, "Mac audio UDP resumed #" + videoEpoch + " resumes=" + current.resumes);
                    fallbackLogged = false;
                }
                if (lastAudioNs >= nextLaneLog) {
                    nextLaneLog = lastAudioNs + 5_000_000_000L;
                    Log.i(TAG, "Mac audio UDP #" + videoEpoch + " sent=" + current.sent
                            + " recovered=" + current.recovered + " gaps=" + current.gaps);
                }
                return true;
            }
            synchronized (writeLock) {
                if (!takesAudio() || current != lane) return false;
                if (current != null && current.usingTcpFallback() && !fallbackLogged) {
                    fallbackLogged = true;
                    Log.i(TAG, "Mac audio TCP fallback #" + videoEpoch + " udp_sent=" + current.sent);
                }
                try {
                    writeMessage(current == null ? VideoWire.MAC_AUDIO : VideoWire.AUDIO_START,
                            head, ByteBuffer.wrap(au), au.length);
                    lastAudioNs = System.nanoTime();
                    return true;
                } catch (IOException e) {
                    closeLane();
                    return false;
                }
            }
        }

        MacPass(Runnable askKeyframe, int codec) {
            this.codec = codec;
            this.askKeyframe = askKeyframe;
        }

        private boolean mine() {
            return !dead && macPass == this;
        }

        @Override public boolean parameters(byte[] config, int w, int h) {
            int[] r = receiverSize;
            // Its decoder was checked for the size it asked for, no more (PROTOCOL.md)
            if (!fitsMacPicture(w, h)) {
                Log.i(TAG, "Mac picture " + w + "x" + h + " is larger than the receiver's " + (r != null ? r[0] + "x" + r[1] : "?"));
                return false;
            }
            synchronized (writeLock) {
                if (!mine()) return true;
                try {
                    resetUdp();
                    confirmed = offered = false;
                    videoFormat(codec, w, h, true);
                    byte[] head = ByteBuffer.allocate(9).putLong(0).put((byte) 1).array();
                    tcpFrame(head, ByteBuffer.wrap(config));
                    formatSent = true;
                    keySent = false;
                } catch (IOException e) {
                    dead = true;
                }
            }
            return true;
        }

        @Override public boolean frame(byte[] data, int length, long ptsUs, boolean keyframe) {
            synchronized (writeLock) {
                if (!mine()) return true;
                if (!formatSent || (!keySent && !keyframe)) return false;
                try {
                    byte[] head = ByteBuffer.allocate(9).putLong(ptsUs).put((byte) (keyframe ? 2 : 0)).array();
                    sendPicture(head, ByteBuffer.wrap(data, 0, length), ptsUs, keyframe ? 2 : 0);
                    if (!keySent && advancedVideo()) {
                        nextRefresh = SystemClock.uptimeMillis() + 450;
                        firstOutputDeadline = SystemClock.uptimeMillis() + 3000;
                    }
                    keySent = true;
                } catch (IOException e) {
                    dead = true;
                }
            }
            return true;
        }

        @Override public void cursorShape(byte[] png, int offset, int length, float w, float h, float hx, float hy) {
            byte[] head = ByteBuffer.allocate(8).putShort(fraction(w)).putShort(fraction(h)).putShort(fraction(hx))
                    .putShort(fraction(hy)).array();
            synchronized (writeLock) {
                if (!mine()) return;
                try {
                    writeMessage(CURSOR_SHAPE, head, ByteBuffer.wrap(png, offset, length), length);
                } catch (IOException e) {
                    dead = true;
                }
            }
        }

        private long nextCursorSample, cursorTotalUs, cursorUiUs, cursorPeakUs, cursorLog;
        private int cursorCount;
        private void cursorAck(ByteBuffer b) {
            if (b.getInt() != videoEpoch) return;
            long us = (System.nanoTime() - b.getLong()) / 1000;
            int uiUs = b.getInt();
            if (us <= 0 || us > 2_000_000 || uiUs < 0 || uiUs > us) return;
            cursorCount++;
            cursorTotalUs += us;
            cursorUiUs += uiUs;
            cursorPeakUs = Math.max(cursorPeakUs, us);
            if (System.nanoTime() >= cursorLog) {
                Log.i(TAG, "cursor #" + videoEpoch + " samples=" + cursorCount
                        + " ui_ack_rtt_ms=" + cursorTotalUs / (1000f * cursorCount)
                        + " ui_ack_peak_ms=" + cursorPeakUs / 1000f
                        + " receiver_ui_ms=" + cursorUiUs / (1000f * cursorCount));
                cursorCount = 0;
                cursorTotalUs = cursorUiUs = cursorPeakUs = 0;
                cursorLog = System.nanoTime() + 2_000_000_000L;
            }
        }

        @Override public void cursorPosition(float x, float y, boolean inside) {
            cursorPosition(x, y, inside, System.nanoTime());
        }

        @Override public void cursorPosition(float x, float y, boolean inside, long queuedNs) {
            boolean sample = confirmed() && inside && queuedNs >= nextCursorSample && (receiverOptions & VideoWire.CURSOR_TIME_CAP) != 0;
            ByteBuffer b = ByteBuffer.allocate(sample ? 17 : 5).putShort(fraction(x)).putShort(fraction(y))
                    .put((byte)(inside ? 1 : 0));
            if (sample) {
                nextCursorSample = queuedNs + 100_000_000L;
                b.putInt(videoEpoch).putLong(queuedNs);
            }
            synchronized (writeLock) {
                if (!mine()) return;
                try {
                    writeMessage(sample ? VideoWire.CURSOR_TIME : CURSOR_POSITION, b.array(), 0, b.capacity());
                } catch (IOException e) {
                    dead = true;
                }
            }
        }

        @Override public boolean alive() {
            return mine() && running && state == STREAMING && !webLost && (codec == CODEC_H264 || takesPassthrough());
        }

        @Override public void end() {
            synchronized (writeLock) {
                boolean had = macPass == this;
                dead = true;
                closeLane();
                if (!had) return;
                macPass = null;
                resetUdp();
                if (!running || webLost) return;
                try {
                    writeMessage(CURSOR_POSITION, new byte[5], 0, 5);
                    // The phone's own picture again, from a keyframe; the encoder wakes up in pump
                    restartStream();
                } catch (IOException ignored) { }
            }
        }
    }
}
