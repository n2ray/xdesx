// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.content.Context;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Surface;
import com.termux.x11.mac.Passthrough;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.PortUnreachableException;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * One connection to a Mac's own Screen Sharing (high-performance mode): DirectSession authenticates (the server's
 * SRP proof is checked), asks for one virtual display of the given size and negotiates the media with keys made
 * for this connection; AvcReceiver takes the authenticated RTP.
 *
 * The connection is the user's: it lasts from their connect until they disconnect (or xdesx ends, or the network
 * drops), whatever is on the screen meanwhile. The picture is separate: a screen showing the Mac attaches a Surface
 * (a hardware decoder is made for it, starting at the next IDR, which it asks the Mac for); taken off the screen it
 * detaches and releases the video decoder while audio continues. MacMediaPort routes the fixed audio and video ports by source address.
 *
 * Ported from the tested prototype (n2ray/xdesk-mac-screen-sharing 2abc482, phone-probe/Viewer.java).
 */
public final class ScreenShareSession {
    public static final String TAG = "XdesxScreenShare";

    /** The connection's life, for the app (ScreenShareSource). On the UI thread. */
    public interface Listener {
        /** Authenticated and the media negotiated. */
        void connected(ScreenShareSession s);
        /** It ended: by close() (reason null) or by an error (the reason to show). */
        void ended(ScreenShareSession s, String reason);
        /** The Mac's sound is not a format this build plays, once per connection (it plays AAC-ELD 48 kHz stereo). */
        default void audioUnsupported(ScreenShareSession s) {}
    }

    /** The picture's, for the screen showing it (ScreenShareActivity). On the UI thread. */
    public interface PictureListener {
        /** The first picture since attach(), this long after it (or after the connect, for the first). */
        void firstFrame(long ms);
        default void cursorChanged(CursorUpdates.Shape shape) {}
        default void modeChanged() {}
        /** The network went away and the session connects again: no picture until the next firstFrame. */
        default void reconnecting() {}
    }

    private static final java.util.Map<String,ScreenShareSession> active=new java.util.HashMap<>();

    public final ScreenShareStore.Host host;
    /** The video and the frame buffer, in pixels: what the decoder, the surface and the pointer's coordinates use. */
    public volatile int width, height;
    /** 桌面缩放: the screen, the Mac's desktop (points) and the video this session asked for. */
    public volatile ScreenShareSizing sizing;
    private ScreenShareSizing pendingSize, lastRenderedSize;
    private volatile int modeGeneration;
    /** The picture's size as the decoder found it in the stream (0 until then): the Mac may give another than asked. */
    public volatile int actualW, actualH;

    /** The picture as the Mac sends it: its own size once known (it may not make the mode asked, e.g. 1600x1200 for a
     * portrait window), else the size asked. The screen shows it in these proportions, never stretched to the window. */
    public int pictureW() { int w = actualW; return w > 0 && actualH > 0 ? w : width; }
    public int pictureH() { int h = actualH; return h > 0 && actualW > 0 ? h : height; }
    private final Context context;
    private final Listener listener;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService input = Executors.newSingleThreadExecutor();
    // Owned from socket allocation, even before direct is ready to accept input.
    private volatile DirectSession transport;
    private volatile DirectSession direct;
    private volatile AvcReceiver receiver;
    private volatile boolean closed;
    /** The decoder for the attached Surface, or null while nothing shows the picture. */
    private volatile MediaCodec codec;
    private volatile PictureQueue submissions;
    private final MacPerformance performance;
    private boolean triedHighRate;
    private boolean inlineRecovery;
    // Opt in before connecting with adb shell setprop log.tag.XdesxFrame DEBUG.
    private static final String TRACE_TAG = "XdesxFrame";
    private final boolean traceFrames = Log.isLoggable(TRACE_TAG, Log.DEBUG);
    // Read on the control executor as well as the UI thread.
    private volatile boolean pictureHidden;
    private static final long STALL_MS = 25_000, ANSWER_MS = 3_000;
    /** Uptime of the last frame shown, of the last stall check and of the last restart it made (inputSent). */
    private volatile long lastFrameMs, lastStallCheckMs, lastStallRestartMs;
    /** Media restarts for a picture that did not come back (armFirstFrameTimer), since the last picture: at most 2. */
    private int mediaRestarts;
    private volatile boolean mediaPaused;

    void setMediaPaused(boolean paused) {
        if (mediaPaused==paused) return;
        mediaPaused=paused;
        send(d -> d.setMediaPaused(mediaPaused,receiver));
    }

    private Thread drain;
    private PictureListener picture;
    private long startNs, attachNs, firstRenderNs, lastRenderNs;
    private int rendered;
    private boolean pictureSeen, anyPicture;
    /** Where the connection is, for the screen's 正在连接 card (ConnectingCard): the Mac woken, the password, the media. */
    public static final int STAGE_CONNECT = 0, STAGE_LOGIN = 1, STAGE_MEDIA = 2, STAGE_PICTURE = 3;
    public volatile int stage = STAGE_CONNECT;

    /** A picture came since the connection started (not only since this screen attached). */
    public synchronized boolean hadPicture() {
        return anyPicture;
    }
    /** Test only: the Mac's clock (its clock_meter) minus ours, and whether it was measured. */
    public volatile long offsetNs;
    public volatile boolean clockCalibrated;
    public volatile double clockRttMs = -1;
    private final ArrayList<Double> pipeline = new ArrayList<>();
    private final ArrayList<Double> ages = new ArrayList<>();

    // --- the codec (n2ray/xdesk-mac-screen-sharing de55ac3, CLAUDE-HEVC-HANDOFF.md) ---
    /**
     * Test only, set by the shell's debug broadcast (BuiltinLinux, cmd ss-codec): "avc" as a phone without an HEVC
     * decoder, "hevc-config-fail" the HEVC decoder failing to configure, "hevc-no-output" no HEVC picture coming.
     */
    public static volatile String testCodec;
    /** An HEVC decoder that started and has had its stream this long without a picture: H.264 instead. */
    private static final long FIRST_FRAME_MS = 8000;
    /**
     * HEVC Main 4:2:0 when the phone has a hardware decoder for the size, else H.264. HEVC that fails (its media, its
     * decoder, no first picture) makes the connection again once with H.264, with the same password: kept for that
     * while HEVC is in use (retryPassword), cleared when the connection ends or has fallen back.
     */
    private volatile boolean hevc;
    private volatile boolean hevcFailed, mediaFailed;
    private char[] retryPassword;
    /** It ended because the Mac did not take the account or password. Set before Listener.ended. */
    public volatile boolean refused;
    /** Which connection (1, or 2 after the fallback): what an older one's decoder or timer reports late is ignored. */
    private volatile int attempt;
    private boolean announced;
    /** The Surface and listener of the screen showing the picture: the decoder is made again for them on fallback. */
    private Surface surface;
    private PictureListener shown;
    private CursorUpdates.Shape cursorShape;
    private Runnable firstFrameTimer;
    /** testCodec when this connection started: a test set later is the next connection's, not this one's. */
    private String test;

    /** "hevc" or "avc": the codec of the connection now. */
    public String codecName() {
        return hevc ? "hevc" : "avc";
    }

    private ScreenShareSession(Context c, ScreenShareStore.Host h, ScreenShareSizing z, Listener l) {
        context = c.getApplicationContext();
        performance=MacPerformance.read(context);
        host = h;
        sizing = z;
        width = z.videoW;
        height = z.videoH;
        listener = l;
    }

    public static synchronized ScreenShareSession forHost(String id) {
        return active.get(id);
    }
    public static void closeAll() {
        java.util.List<ScreenShareSession> sessions;
        synchronized(ScreenShareSession.class){sessions=new java.util.ArrayList<>(active.values());}
        for(ScreenShareSession s:sessions)s.close();
    }

    /** Connects; the password is cleared once the authentication used it. */
    public static synchronized ScreenShareSession start(Context c, ScreenShareStore.Host h, char[] password,
                                                        ScreenShareSizing z, Listener l, boolean projecting) {
        if (active.containsKey(h.id)) { Arrays.fill(password,(char)0); return active.get(h.id); }
        ScreenShareSession s = new ScreenShareSession(c, h, z, l);
        // Chosen before the connection and any attach: the decoder made for a screen is of this codec
        String test = testCodec;
        s.test = test;
        boolean castAvc = projecting && test == null && !h.measure && hardware("video/avc", s.width, s.height) != null;
        String hevcDecoder = castAvc || "avc".equals(test) ? null : hardware("video/hevc", s.width, s.height);
        s.hevc = hevcDecoder != null;
        if (s.hevc) s.retryPassword = password.clone();
        Log.i(TAG, "CODEC " + (s.hevc ? "hevc " + hevcDecoder : castAvc ? "avc (wireless display)" : "avc (no hardware HEVC decoder for "
            + s.width + "x" + s.height + (test != null ? ", test " + test : "") + ")"));
        active.put(h.id,s);
        Thread t = new Thread(() -> s.run(password), "screen-sharing");
        t.start();
        return s;
    }

    /** Connected, or still connecting (not ended). */
    public boolean alive() {
        return !closed;
    }

    public boolean connected() {
        return direct != null && !closed;
    }

    /** Disconnects: sockets and decoder; the Mac's display layout comes back when its sharing session ends. */
    public void close() {
        closed = true;
        DirectSession d = transport;
        if (d != null) d.close();
        input.shutdown();
        detach();
        clearRetryPassword();
        synchronized (ScreenShareSession.class) {
            active.remove(host.id,this);
        }
    }

    // --- the picture ---

    /** Called on the UI thread once the content bounds settle. Keep the authenticated session. */
    void fitWindow(ScreenShareSizing next){
        if(closed || host.fixed1080)return;
        pendingSize=next;
        if(direct==null || receiver==null)return;
        if(width==next.videoW && height==next.videoH && sizing.desktopW==next.desktopW && sizing.desktopH==next.desktopH)return;
        changeMode(next);
    }

    private void changeMode(ScreenShareSizing next){
        sizing=next;width=next.videoW;height=next.videoH;
        actualW=actualH=0;  // the new mode's own size comes with its stream
        int generation=++modeGeneration;
        send(d->{
            if(modeGeneration!=generation)return;
            d.hevc = hevc;
            d.resizeDisplay(next);
            // The Mac replaces its virtual display asynchronously. Give its media endpoints
            // time to restart before offering the new keys, without blocking keyboard input.
            ui.postDelayed(()->send(current->{
                if(current==d && generation==modeGeneration && !mediaPaused && receiver!=null)current.resumeMedia(receiver);
            }),500);
        });
        if(surface!=null && shown!=null){shown.modeChanged();attach(surface,shown);}
        Log.i(TAG,"WINDOW_MODE "+next);
    }

    // The local decoder stays warm until the receiver acknowledges its first decoded picture.
    private volatile MacRelay relay;
    private boolean failedVisit;

    private void stopRelay() {
        MacRelay old = relay;
        relay = null;
        if (old == null) return;
        Passthrough p = old.revoke();
        if (p != null) new Thread(p::end, "mac-return-desktop").start();
    }

    synchronized boolean preferCastAvc(PictureListener owner) {
        // A Mac connected before casting can renegotiate on its authenticated
        // control socket. Only the next media epoch may feed the new decoder.
        if (shown == owner && !closed && hevc && !hevcFailed && test == null && !host.measure &&
                pictureSeen && direct != null && receiver != null && !pictureHidden && !mediaPaused &&
                hardware("video/avc", width, height) != null) {
            hevc = false;
            clearRetryPassword();
            Log.i(TAG, "CODEC avc (moving to wireless fullscreen)");
            changeMode(sizing);
            return true;
        }
        return false;
    }

    // Main thread. Only the current viewer on the actual wireless display may take it over.
    synchronized Passthrough route(PictureListener owner, int display, Passthrough.Provider provider) {
        if (shown != owner || closed) return null;
        long now = android.os.SystemClock.uptimeMillis();
        if (provider == null) failedVisit = false;
        if (provider != null && preferCastAvc(owner)) return null;
        MacRelay current = relay;
        if (current != null) {
            Passthrough p = current.confirmed();
            boolean failed = current.failed(now);
            if (provider == null || current.display != display || failed || current.hevc != hevc) {
                stopRelay();
                if (failed && provider != null) {
                    failedVisit = true;
                    Log.w(TAG, "Mac direct unavailable, keeping desktop until fullscreen re-entry");
                }
                if (codec == null && surface != null && surface.isValid() && !mediaPaused) attach(surface, owner);
                return null;
            }
            if (p != null) {
                if (codec != null) {
                    releaseDecoder();
                    Log.i(TAG, "Mac direct confirmed, local decoder released");
                }
                return p;
            }
        } else if (provider != null && !failedVisit && !pictureHidden && !mediaPaused &&
                !host.measure && pictureSeen && codec != null && direct != null) {
            AvcReceiver source = receiver;
            if (source == null) return null;
            relay = new MacRelay(provider, display, hevc, now, () -> {
                MacRelay ownerRelay = relay;
                if (ownerRelay == null || source != receiver || pictureHidden) return;
                boolean handoff = ownerRelay.confirmed() == null;
                if (handoff) source.requestRefresh();
                else source.requestRelayRefresh();
                // Wake the Mac during handoff. Once confirmed, FIR alone can
                // wake a still source without a second framebuffer update burst.
                if (handoff)
                    send(d -> { if (source == receiver && relay == ownerRelay && ownerRelay.confirmed() == null)
                        d.requestFullUpdate(); });
            });
            relay.requestKey();
        }
        return null;
    }

    /** A screen shows the Mac: decode into this Surface from the next IDR on. */
    public synchronized void attach(Surface surface, PictureListener l) {
        stopRelay();
        releaseDecoder();
        if (closed) return;
        this.surface = surface;
        shown = l;
        l.cursorChanged(cursorShape);
        picture = l;
        attachNs = System.nanoTime();
        pictureSeen = false;
        boolean h = hevc;
        String mime = h ? "video/hevc" : "video/avc";
        MediaCodec c = null;
        try {
            String name = hardware(mime, width, height);
            if (name == null && !h) name = decoder();
            if (name == null) throw new IllegalStateException("no hardware " + mime + " decoder");
            String fast = h ? null : lowLatencyAvc(width,height);
            if (fast != null && !fast.equals(name)) {
                try {
                    c = openDecoder(fast, mime, surface);
                } catch (IOException | RuntimeException refused) {
                    Log.w(TAG, "AVC low-latency component unavailable, trying " + name, refused);
                }
            }
            if (c == null) c = openDecoder(name, mime, surface);
            name = c.getName();
            final MediaCodec target=c;
            if (performance.lowDelay && !inlineRecovery)
                submissions=new PictureQueue((data,ns,flags,due,generation) ->
                        submit(target,data,data.length,ns,flags,due,generation), error ->
                        ui.post(() -> {
                            if (closed || codec!=target || pictureHidden || surface==null || shown==null) return;
                            Log.w(TAG,"Video submit worker failed, returning to inline decode",error);
                            inlineRecovery=true;
                            attach(surface,shown);
                        }));
            codec = c;
            if (traceFrames) Log.d(TRACE_TAG,"attach id="+System.identityHashCode(c)+" size="+width+"x"+height+" codec="+name);
            final MediaCodec mine = c;
            drain = new Thread(() -> drain(mine), "screen-sharing-render");
            drain.start();
            Log.i(TAG, "ATTACH size=" + width + "x" + height + " decoder=" + name);
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "decoder", e);
            if (submissions!=null) { submissions.close(); submissions=null; }
            if (c != null) c.release();
            codec = null;
            if (h) hevcFail("decoder configure: " + e.getMessage(), attempt);
            return;
        }
        pictureHidden = false;
        armFirstFrameTimer();
        AvcReceiver r = receiver;
        if (r != null) r.wantKeyframe = true;
        send(d -> {
            if (!pictureHidden && !mediaPaused) d.showPicture(receiver);
        });
    }

    private MediaCodec openDecoder(String name, String mime, Surface surface) throws IOException {
        MediaCodec c = MediaCodec.createByCodecName(name);
        try {
            if (hevc && "hevc-config-fail".equals(test)) throw new IllegalStateException("test: HEVC configure failure");
            MediaFormat fmt = MediaFormat.createVideoFormat(mime, width, height);
            fmt.setInteger(MediaFormat.KEY_LOW_LATENCY, 1);
            fmt.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 4 * 1024 * 1024);
            // HyperOS votes a display rate for every video. With the picture fullscreen on HDMI that vote can apply the
            // phone's mode number to the monitor (5: 1280x1024 there) for 40 ms, a flicker. This key of theirs turns the
            // vote off (libmimediacodec, MiMediaCodec::configure); elsewhere it is unknown and ignored.
            fmt.setInteger("video-analysis-mode", 1);
            c.configure(fmt, surface, null, 0);
            c.setOnFrameRenderedListener(this::rendered, ui);
            c.start();
            if (traceFrames) Log.d(TRACE_TAG,"decoder "+name+" lowLatencyFeature="+
                c.getCodecInfo().getCapabilitiesForType(mime).isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency)+
                " inputLowLatency="+c.getInputFormat().getInteger(MediaFormat.KEY_LOW_LATENCY,-1));
            return c;
        } catch (RuntimeException failure) {
            c.release();
            throw failure;
        }
    }

    private static String lowLatencyAvc(int w, int h) {
        MediaFormat fmt = MediaFormat.createVideoFormat("video/avc",w,h);
        fmt.setFeatureEnabled(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency,true);
        for (MediaCodecInfo i : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (i.isEncoder() || !i.isHardwareAccelerated()) continue;
            try {
                if (i.getCapabilitiesForType("video/avc").isFormatSupported(fmt)) return i.getName();
            } catch (IllegalArgumentException ignored) { }
        }
        return null;
    }

    /** Taken off the screen: the decoder goes; the connection stays. */
    public void detach() {
        synchronized (this) {
            stopRelay();
            surface = null;
            shown = null;
        }
        pictureHidden = true;
        send(d -> {
            if (pictureHidden) d.hidePicture(receiver);
        });
        releaseDecoder();
    }

    private void releaseDecoder() {
        MediaCodec c;
        Thread d;
        PictureQueue pending;
        synchronized (this) {
            pending=submissions;
            submissions=null;
            c = codec;
            d = drain;
            codec = null;
            drain = null;
            picture = null;
            // A screen that went (or a new Surface) is no reason for H.264: the wait is for an attached decoder only
            cancelFirstFrameTimer();
        }
        if (pending!=null) pending.close();
        if (c == null) return;
        try {
            if (pending!=null) pending.join();
            if (d != null) d.join(300);
        } catch (InterruptedException ignored) { }
        try {
            c.stop();
        } catch (RuntimeException ignored) { }
        c.release();
        Log.i(TAG, "DETACH " + media());
    }

    /**
     * The DETACH line: what each stream got since the media configuration and, when no picture came out of it, why the
     * numbers say it did not. A session that connected and stayed black used to leave nothing behind but DETACH; the
     * owner reads this one line instead of a build round (beta.43: video rtp=0, the Mac sent nothing).
     */
    private String media() {
        AvcReceiver r = receiver;
        DirectSession d = direct;
        String sound = d == null ? "-" : d.audioReceived();
        if (r == null) return "no session (audio " + sound + ")";
        String video = "video " + r.received();
        if (r.epochFrames() == 0) video += " | no picture: " + r.noPicture();
        return video + " | audio " + sound;
    }

    private void rendered(MediaCodec c, long pts, long ns) {
        if (pts <= 0) return;
        long delivered = System.nanoTime();
        if (traceFrames) Log.d(TRACE_TAG,"render id="+System.identityHashCode(c)+" pts="+pts+" rendered="+ns+" callback="+delivered);
        PictureListener l;
        long since;
        boolean first;
        synchronized (this) {
            if (c != codec) return;
            if (host.measure || traceFrames) {
                if (rendered++ == 0) firstRenderNs = delivered;
                lastRenderNs = delivered;
                if (host.measure) pipeline.add((delivered - pts * 1000) / 1e6);
            }
            if (pictureSeen) return;
            DirectSession playing=direct;
            if (playing!=null && !playing.rate.rendered(pts)) return;
            // Regular sessions need just the first presentation on each newly attached decoder.
            if (!host.measure && !traceFrames) c.setOnFrameRenderedListener(null,null);
            pictureSeen = true;
            mediaRestarts = 0;
            lastRenderedSize = sizing;
            cancelFirstFrameTimer();
            l = picture;
            since = (delivered - (anyPicture ? attachNs : startNs)) / 1000000;
            first = !anyPicture;
            anyPicture = true;
        }
        AvcReceiver r = receiver;
        Log.i(TAG, "FIRST_FRAME ms=" + since + (first ? " (connect)" : " (shown again)") + " codec=" + codecName()
            + " attempt=" + attempt + " firs=" + (r != null ? r.firs : -1));
        if (l != null) l.firstFrame(since);
        DirectSession live=direct;
        if (live!=null && live.rate.high() && !live.rate.pending())
            checkHighRate(live,c,android.os.SystemClock.uptimeMillis()+14_000);
        if (performance.source && !triedHighRate && live!=null && !closed && !pictureHidden &&
                !mediaPaused && relay==null && hevc) {
            triedHighRate=true;
            ui.postDelayed(() -> {
                if (closed || live!=direct || codec!=c || pictureHidden || mediaPaused || relay!=null) return;
                AvcReceiver active=receiver;
                if (active==null) return;
                live.rate.start(active.epoch(),live.underruns());
                Log.i(TAG,"Mac requesting 120 Hz at unchanged resolution");
                changeMode(sizing);
            },500);
        }
    }

    private void checkHighRate(DirectSession live,MediaCodec decoder,long end) {
        ui.postDelayed(() -> {
            if (closed || direct!=live || codec!=decoder || pictureHidden || mediaPaused ||
                    relay!=null || !live.rate.high() || live.rate.pending()) return;
            boolean expired=android.os.SystemClock.uptimeMillis()>=end;
            if (live.rate.withdraw(live.underruns(),expired)) {
                Log.i(TAG,"Mac 120 Hz withdrawn, returning to 60 Hz");
                changeMode(sizing);
            } else if (!expired) checkHighRate(live,decoder,end);
        },500);
    }

    private void drain(MediaCodec c) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long previousReturn=0, maxGap=0, maxWait=0;
        int timeouts=0;
        try {
            while (!closed) {
                // attach() can hold the session monitor while joining this thread.
                if (codec != c) return;
                long poll=traceFrames ? System.nanoTime() : 0;
                int idx = c.dequeueOutputBuffer(info, 20000);
                if (codec != c) return;
                long ready=traceFrames ? System.nanoTime() : 0;
                if (traceFrames) {
                    if (previousReturn!=0) maxGap=Math.max(maxGap,poll-previousReturn);
                    maxWait=Math.max(maxWait,ready-poll);
                    previousReturn=ready;
                    if (idx==MediaCodec.INFO_TRY_AGAIN_LATER) timeouts++;
                }
                if (idx >= 0) {
                    boolean end = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
                    if (!end && info.size > 0) {
                        long submit=System.nanoTime();
                        c.releaseOutputBuffer(idx, submit);
                        DirectSession live=direct;
                        if (live!=null && live.clock.lowDelay && codec==c)
                            live.clock.released(info.presentationTimeUs,submit);
                        // Every picture passes here; onFrameRendered reports only some on this phone (the cover came
                        // up with pictures still arriving)
                        lastFrameMs = android.os.SystemClock.uptimeMillis();
                        if (traceFrames) {
                            long released=System.nanoTime();
                            Log.d(TRACE_TAG,"out id="+System.identityHashCode(c)+" pts="+info.presentationTimeUs+
                                " poll="+poll+" ready="+ready+" submit="+submit+" released="+released+
                                " timeouts="+timeouts+" maxGap="+maxGap+" maxWait="+maxWait);
                            maxGap=maxWait=0;
                            timeouts=0;
                        }
                    }
                    else c.releaseOutputBuffer(idx, false);
                    if (end) break;
                } else if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    MediaFormat f = c.getOutputFormat();
                    Log.i(TAG, "FORMAT " + f);
                    noteActual(f);
                }
            }
        } catch (IllegalStateException e) {
            // Released by a detach meanwhile: nothing. The decoder still the one in use failing: HEVC's end
            if (codec == c) {
                Log.w(TAG, "decoder output", e);
                // Only the decoder in use counts (codec == c): an old one's late error is not this connection's
                if (hevc) hevcFail("decoder: " + e.getMessage(), attempt);
            }
        }
    }

    /** The size the stream really has (its crop): kept for the settings' "last connection" line. */
    private void noteActual(MediaFormat f) {
        int w = f.containsKey("crop-right") ? f.getInteger("crop-right") - f.getInteger("crop-left") + 1 : f.getInteger(MediaFormat.KEY_WIDTH);
        int h = f.containsKey("crop-bottom") ? f.getInteger("crop-bottom") - f.getInteger("crop-top") + 1 : f.getInteger(MediaFormat.KEY_HEIGHT);
        if (w == actualW && h == actualH) return;
        actualW = w;
        actualH = h;
        boolean asked = w == width && h == height;
        Log.i(TAG, "VIDEO " + w + "x" + h + (asked ? " as asked" : " (asked " + width + "x" + height + ")"));
        ui.post(() -> { if (!closed && shown != null) shown.modeChanged(); });  // fitted to what came
    }

    private long sourceStart;
    private int sourceFrames,sourceEpoch=-1;
    private void sourceRate(long ns,int epoch) {
        if (sourceEpoch!=epoch || ns<=sourceStart) {
            sourceStart=ns;
            sourceFrames=0;
            sourceEpoch=epoch;
            return;
        }
        sourceFrames++;
        if (ns-sourceStart>=2_000_000_000L) {
            Log.i(TAG,"Mac source access units="+sourceFrames+" span_ms="+(ns-sourceStart)/1_000_000L);
            sourceStart=ns;
            sourceFrames=0;
        }
    }

    /** One access unit from the Mac: to the decoder if a screen shows the picture and it has had its IDR. */
    private void frame(byte[] data, int size, long ns, int flags, long dueNs) {
        AvcReceiver activeSource = receiver;
        DirectSession live=direct;
        if (live==null || activeSource==null || (activeSource.hevc!=null)!=hevc ||
                !live.rate.accepts(activeSource.epoch())) return;
        if (performance.source) {
            sourceRate(ns,activeSource.epoch());
            live.rate.sample(activeSource.epoch(),(int)activeSource.stamp,live.clock.video.rateHz(),ns);
        }
        MacRelay current = relay;
        if (current != null && !closed && !pictureHidden && !mediaPaused &&
                current.forward(data, size, ns, activeSource.relayTime(ns), (flags & 1) != 0, pictureW(), pictureH()))
            lastFrameMs = android.os.SystemClock.uptimeMillis();
        MediaCodec c = codec;
        if (c == null || (activeSource.hevc != null) != hevc) return;
        PictureQueue q=submissions;
        if (q!=null) {
            if (codec==c && receiver==activeSource &&
                    !q.put(data,size,ns,flags,dueNs,activeSource.generation()) && codec==c && q==submissions)
                activeSource.decoderDropped();
        } else submit(c,data,size,ns,flags,dueNs,activeSource.generation());
    }

    private void submit(MediaCodec c,byte[] data,int size,long ns,int flags,long dueNs,int generation) {
        AvcReceiver r = receiver;
        if (r==null || r.generation()!=generation || codec!=c || mediaPaused ||
                (r.wantKeyframe && (flags & 1) == 0)) return;
        DirectSession d = direct;
        if (d == null) return;
        long arrived = System.nanoTime();
        // Recheck even for the picture already waiting when the user starts dragging.
        while (!closed && !pictureHidden && codec == c) {
            long wait = d.clock.videoDeadline(ns, dueNs) - System.nanoTime();
            if (wait <= 0) break;
            java.util.concurrent.locks.LockSupport.parkNanos(Math.min(wait, 10000000L));
        }
        if (closed || pictureHidden || mediaPaused || codec != c || direct != d ||
                receiver!=r || r.generation()!=generation) return;
        d.clock.lastVideoWaitMs = (System.nanoTime() - arrived) / 1_000_000L;
        if (hevc && "hevc-no-output".equals(test)) return;  // test: the decoder gets nothing, so shows nothing
        try {
            int idx = c.dequeueInputBuffer(20000);
            if (idx < 0) {
                if (codec == c && r != null && !closed && !pictureHidden) r.decoderDropped();
                return;
            }
            ByteBuffer buf = c.getInputBuffer(idx);
            if (buf == null || size > buf.capacity()) {
                // Return the slot even when a large keyframe does not fit.
                c.queueInputBuffer(idx, 0, 0, 0, 0);
                if (codec == c && !closed && !pictureHidden) {
                    if (hevc) hevcFail("decoder input too small or unavailable", attempt);
                    else if (r != null) r.decoderDropped();
                }
                return;
            }
            buf.clear();
            buf.put(data, 0, size);
            long queue=traceFrames ? System.nanoTime() : 0;
            if (d.rate.pending()) d.rate.submitting(r.epoch(),ns/1000);
            if (d.clock.lowDelay) d.clock.submitted(ns/1000,System.nanoTime());
            c.queueInputBuffer(idx, 0, size, ns / 1000, flags);
            long queued=System.nanoTime();
            d.clock.lastSubmitAgeMs = (queued - ns) / 1_000_000L;
            if (traceFrames) {
                Log.d(TRACE_TAG,"in id="+System.identityHashCode(c)+" pts="+(ns/1000)+
                    " arrived="+arrived+" due="+dueNs+" queue="+queue+" queued="+queued);
            }
        } catch (IllegalStateException | java.nio.BufferOverflowException | IllegalArgumentException e) {
            // Detached meanwhile (released under us), or the decoder in use failing
            if (codec==c) {
                Log.w(TAG, "decoder input", e);
                if (hevc) hevcFail("decoder input: " + e, attempt);
            }
        }
    }

    // --- HEVC's fallback ---

    /**
     * HEVC failed in connection `my`: once, and only for the connection now, its media ends so run() makes it again
     * with H.264. A late report of an older connection's decoder or timer is not this one's.
     */
    private void hevcFail(String why, int my) {
        if (!hevc || hevcFailed || closed || my != attempt) return;
        hevcFailed = true;
        Log.w(TAG, "HEVC_FALLBACK " + why + ": H.264 next");
        DirectSession d = direct;
        if (d != null) d.close();
    }

    /**
     * The wait for HEVC's first picture: only with the connection up, a decoder attached and started, and no picture
     * yet in this connection. A detach, a new Surface, a disconnect cancel it (releaseDecoder, close); an attach
     * starts it again.
     */
    private synchronized void armFirstFrameTimer() {
        cancelFirstFrameTimer();
        if (closed || codec == null || direct == null || pictureSeen || pictureHidden) return;
        final MediaCodec c = codec;
        final int my = attempt;
        Runnable timer = new Runnable() {
            private int retries;
            @Override public void run() {
                synchronized (ScreenShareSession.this) {
                    if (firstFrameTimer != this || codec != c || closed || pictureHidden || pictureSeen || my != attempt) return;
                    DirectSession live=direct;
                    if (live!=null && live.rate.fallback()) {
                        Log.w(TAG,"Mac 120 Hz did not start, returning to 60 Hz");
                        changeMode(sizing);
                        return;
                    }
                    if (anyPicture && retries++ < 2) {
                        Log.i(TAG,"Waiting for picture "+(receiver==null?"disconnected":receiver.progress()));
                        send(d -> {
                            synchronized (ScreenShareSession.this) {
                                if (pictureHidden || pictureSeen || codec != c || receiver == null) return;
                            }
                            d.showPicture(receiver);
                        });
                        ui.postDelayed(this, 3000);
                        return;
                    }
                    firstFrameTimer = null;
                    if (anyPicture && lastRenderedSize != null && lastRenderedSize != sizing) {
                        Log.w(TAG, "No frame after resize "+(receiver==null?"disconnected":receiver.progress())+"; restoring last rendered mode " + lastRenderedSize);
                        changeMode(lastRenderedSize);
                        return;
                    }
                    // Back on screen after a long while (left xdesx, the Mac's display asleep): asking for a keyframe
                    // twice brought nothing, the Mac's media had stopped; it stayed black until a turn or a resize
                    // sent its display mode and a new media offer. The same here, at the size it has
                    if (anyPicture && !mediaPaused && mediaRestarts++ < 2) {
                        Log.w(TAG, "No frame after showing again "+(receiver==null?"disconnected":receiver.progress())+"; restarting the Mac's media");
                        changeMode(sizing);
                        return;
                    }
                }
                if (hevc) hevcFail("no first picture on current surface", my);
            }
        };
        firstFrameTimer = timer;
        if (anyPicture && performance.lowDelay) {
            ui.postDelayed(() -> {
                synchronized (ScreenShareSession.this) {
                    if (firstFrameTimer!=timer || closed || codec!=c || pictureSeen || pictureHidden ||
                            mediaPaused || receiver==null || !receiver.wantKeyframe) return;
                    receiver.requestRefresh();
                }
            },350);
        }
        DirectSession live=direct;
        ui.postDelayed(timer,live!=null && live.rate.pending() ? 2800 : anyPicture ? 1300 : FIRST_FRAME_MS);
    }

    private synchronized void cancelFirstFrameTimer() {
        if (firstFrameTimer != null) ui.removeCallbacks(firstFrameTimer);
        firstFrameTimer = null;
    }

    private synchronized void clearRetryPassword() {
        if (retryPassword != null) Arrays.fill(retryPassword, (char) 0);
        retryPassword = null;
    }

    /** A hardware decoder of this type for the size, by name; null when there is none. */
    private static String hardware(String mime, int w, int h) {
        for (MediaCodecInfo i : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (i.isEncoder() || !i.isHardwareAccelerated() || !Arrays.asList(i.getSupportedTypes()).contains(mime)) continue;
            try {
                MediaCodecInfo.VideoCapabilities v = i.getCapabilitiesForType(mime).getVideoCapabilities();
                if (v != null && v.isSizeSupported(w, h)) return i.getName();
            } catch (IllegalArgumentException ignored) { }
        }
        return null;
    }

    // --- input ---

    /** Apple pointer: mask bits 1 left, 2 right, 4 middle, 8/16 wheel up/down, 32/64 left/right; x, y in pixels. */
    public void pointer(int mask, int x, int y) {
        if (asleep) { if (mask != 0) ui.post(this::wake); return; }  // the waking click is not the Mac's
        if (mask != 0) inputSent();
        DirectSession current = direct;
        if (current != null) {
            long now=System.nanoTime();
            if (mask!=0) current.clock.interact(now);
            current.clock.pointer(mask,x,y,now);
        }
        send(d -> d.pointer(mask, x, y));
    }

    public void wheel(int buttons, int wheel, int x, int y, int points) {
        if (asleep) { ui.post(this::wake); return; }
        inputSent();
        DirectSession active=direct;
        if (active!=null) active.clock.interact(System.nanoTime());
        send(d -> d.wheel(buttons, wheel, x, y, Math.min(384, points)));
    }

    /** An X keysym down or up. */
    public void key(boolean down, int keysym) {
        if (asleep) { if (down) ui.post(this::wake); return; }
        if (down) inputSent();
        DirectSession active=direct;
        if (active!=null && down) active.clock.interact(System.nanoTime());
        send(d -> d.key(down, keysym));
    }

    /**
     * A stream the Mac stopped while the picture stayed on screen (its display asleep after a while idle: the last
     * frame stays, pink or black, and a click brings nothing): a click, a key or a scroll after STALL_MS without a
     * frame that gets none within ANSWER_MS restarts the Mac's media as a turn would (changeMode at this size). An idle
     * Mac still sends a frame now and then (seen: every 1 to 21 s); the pointer's moves alone change nothing on its
     * screen (the cursor is drawn here), so they do not count. At most once a minute.
     */
    /** Asleep: the screen shows SleepCover (ScreenShareActivity), the next press wakes and is not sent. */
    public volatile boolean asleep;
    /** Uptime of the last wake, so the cover knows when a picture came after it. */
    public volatile long wokenMs;

    /** A picture was shown before, it is on screen, and the Mac has sent none for ms. */
    public boolean idleFor(long ms) {
        return anyPicture && !pictureHidden && !mediaPaused && (codec != null || relay != null) && lastFrameMs > 0
                && android.os.SystemClock.uptimeMillis() - lastFrameMs > ms;
    }

    public long lastFrameMs() { return lastFrameMs; }

    /** Magenta all over: what a Mac often leaves as its last frame when its display goes to sleep. */
    static boolean asleepPicture(int[] pixels) {
        for (int p : pixels) if ((p >> 16 & 255) < 240 || (p >> 8 & 255) > 16 || (p & 255) < 240) return false;
        return pixels.length > 0;
    }

    /** The Mac stopped long ago: restart its media now (as a turn), no waiting for an answer to a click. UI thread. */
    public void wake() {
        if (!asleep || closed) return;
        asleep = false;
        wokenMs = android.os.SystemClock.uptimeMillis();
        lastStallRestartMs = wokenMs;
        Log.i(TAG, "Woken after " + (wokenMs - lastFrameMs) / 1000 + " s without a frame: restarting the Mac's media");
        changeMode(sizing);
    }

    private void inputSent() {
        final long at = android.os.SystemClock.uptimeMillis();
        if (at - lastFrameMs < STALL_MS || at - lastStallCheckMs < ANSWER_MS) return;
        lastStallCheckMs = at;
        ui.postDelayed(() -> {
            synchronized (this) {
                if (closed || pictureHidden || mediaPaused || (codec == null && relay == null) || !anyPicture || lastFrameMs >= at) return;
                if (android.os.SystemClock.uptimeMillis() - lastStallRestartMs < 60_000) return;
                lastStallRestartMs = android.os.SystemClock.uptimeMillis();
            }
            Log.w(TAG, "No frame for " + (at - lastFrameMs) / 1000 + " s and none after input: restarting the Mac's media");
            changeMode(sizing);
        }, ANSWER_MS);
    }

    private interface Write { void run(DirectSession d) throws Exception; }

    private void send(Write w) {
        final DirectSession d = direct;
        if (d == null || closed || input.isShutdown()) return;
        try {
            input.execute(() -> {
                if (d != direct || closed) return;
                try {
                    w.run(d);
                } catch (Exception e) {
                    Log.w(TAG, "input: connection lost", e);
                    d.close();
                }
            });
        } catch (RuntimeException ignored) { }
    }

    // --- the connection ---

    private void run(char[] password) {
        String reason = null;
        startNs = System.nanoTime();
        Log.i(TAG, "CONNECT host=" + host.host + " size=" + width + "x" + height + " (" + sizing + ") codec=" + codecName());
        try {
            Exception failure = null;
            try {
                connect(password);
            } catch (Exception e) {
                failure = e;
                if (e instanceof DirectSession.InitialUpdateException && !closed && hevc) {
                    char[] retry;
                    synchronized (this) { retry = retryPassword == null ? null : retryPassword.clone(); }
                    if (retry != null) {
                        Log.w(TAG,"Retrying initial control handshake with HEVC unchanged",e);
                        try { connect(retry); failure=null; }
                        catch (Exception second) { failure=second; }
                        finally { Arrays.fill(retry,(char)0); }
                    }
                }
            }
            // HEVC that failed once its media was being set up (not the login, not a disconnect): the same connection
            // again with H.264, once, with the password kept for it. Without HEVC, or after a picture with no failure
            // of its own, an end is the end
            if (!closed && hevc && (hevcFailed || (mediaFailed && !anyPicture))) {
                char[] again;
                synchronized (this) {
                    again = retryPassword;
                    retryPassword = null;
                }
                if (again != null) {
                    Log.i(TAG, "HEVC_FALLBACK reconnecting with H.264" + (failure != null ? " after: " + failure : ""));
                    try {
                        switchToAvc();
                        failure = null;
                        connect(again);
                    } finally {
                        // Cancellation may precede the login that normally clears this copy.
                        Arrays.fill(again, (char) 0);
                    }
                }
            }
            failure = reconnect(failure);
            if (failure != null) throw failure;
        } catch (Exception e) {
            if (!closed) {
                Log.e(TAG, "session", e);
                refused = e instanceof AppleLogin.Refused;
                reason = e.getMessage() != null ? e.getMessage() : e.toString();
            }
        } finally {
            Arrays.fill(password, (char) 0);
            clearRetryPassword();
            direct = null;
            receiver = null;
            if (host.measure || traceFrames) summary();
            close();
            final String why = reason;
            ui.post(() -> listener.ended(this, why));
        }
    }

    /** Waits between the tries after a lost network, in seconds: about a minute and a half with their own time-outs. */
    private static final int[] RECONNECT_S = {1, 2, 4, 8, 8, 8, 8, 8};
    private boolean macEnded;

    /**
     * The network went away under a picture (another Wi-Fi, the phone's radio off for a moment): connects again, on the
     * same screen, with the password HEVC keeps until the connection ends (retryPassword). Without it, or when the Mac
     * itself ended the session, the end is the end. Returns why it stopped, or null for the user's own disconnect.
     */
    private Exception reconnect(Exception failure) throws InterruptedException {
        if (!hadPicture()) return failure; // it never worked: the reason is the answer
        for (int i = 0; i < RECONNECT_S.length && !closed && !macEnded && !(failure instanceof AppleLogin.Refused); i++) {
            char[] again;
            synchronized (this) {
                if (pictureSeen) i = 0; // it had come back: a new loss
                if (retryPassword == null || hevcFailed) break;
                again = retryPassword.clone();
                pictureSeen = false;
            }
            Log.i(TAG, "RECONNECT try=" + (i + 1) + (failure != null ? " after: " + failure : ""));
            stage = STAGE_CONNECT;
            ui.post(() -> {
                PictureListener l = shown;
                if (closed || l == null || surface == null || !surface.isValid()) return;
                attach(surface, l); // a decoder for the new stream
                l.reconnecting();
            });
            try {
                for (int n = RECONNECT_S[i] * 4; n > 0 && !closed; n--) Thread.sleep(250);
                if (closed) return null;
                connect(again);
                failure = null;
            } catch (InterruptedException e) {
                throw e;
            } catch (Exception e) {
                failure = e;
            } finally {
                Arrays.fill(again, (char) 0);
            }
        }
        if (closed || macEnded || failure instanceof AppleLogin.Refused) return failure;
        return new IOException(context.getString(com.termux.x11.app.R.string.xd_ss_lost), failure);
    }

    /** One connection with the codec chosen now: returns or throws when its media ends. Clears the password. */
    private void connect(char[] password) throws Exception {
        final int my = ++attempt;
        mediaFailed = false;
        // At home, straight over the local network when this Mac's key answers there (MacLan); else the saved address
        String address = MacLan.pick(context, host);
        if (closed) return;
        try (DirectSession d = new DirectSession(context, address, width, height, sizing.desktopW, sizing.desktopH, !host.fixed1080)) {
            transport = d;
            d.clock.splitAudio=performance.splitAudio;
            d.clock.nativeAudio=performance.nativeAudio;
            d.clock.catchUp=performance.catchUp;
            d.clock.fastAudio=performance.fastAudio;
            d.clock.interactiveVideo=performance.interactiveVideo;
            d.clock.lowDelay=performance.lowDelay;
            if (closed) return;
            d.cursorChanged = shape -> ui.post(() -> {
                if (closed || my != attempt) return;
                cursorShape = shape;
                if (shown != null) shown.cursorChanged(shape);
            });
            d.cursorChanged.accept(null);
            d.hevc = hevc;
            d.audioUnsupported = () -> ui.post(() -> {
                if (!closed && my == attempt) listener.audioUnsupported(this);
            });
            if (host.measure && my == 1) calibrate(d.host);
            try (AvcReceiver.Reader reader = new AvcReceiver.Reader(d.video)) {
                byte[] seed;
                try {
                    seed = d.start(host.account, password, v -> stage = v);
                } catch (Exception e) {
                    // Past the login the media was being set up: for HEVC a reason to try H.264
                    mediaFailed = d.configuringMedia;
                    throw e;
                } finally {
                    Arrays.fill(password, (char) 0);
                }
                stage = STAGE_PICTURE;
                // Logged in: the key is this Mac's. Learn where it is at home, for the next connection
                MacLan.rememberKey(context, host.id, d.serverKey);
                if (address.equals(host.host)) MacLan.learn(context, host);
                AvcReceiver r = new AvcReceiver(seed, d.clock);
                if (d.hevc) r.hevc = new HevcPicture();
                r.feedback = d.feedback;
                receiver = r;
                d.clock.relay = (au, pts, mapped) -> {
                    MacRelay current = relay;
                    if (direct != d || current == null || closed || pictureHidden || mediaPaused) return false;
                    Passthrough pass = current.confirmed();
                    return pass != null && pass.audio(au, pts, mapped);
                };
                direct = d;
                if (mediaPaused) send(current -> current.setMediaPaused(mediaPaused,receiver));
                if (closed) return;
                if (pictureHidden) send(session -> {
                    if (pictureHidden) session.hidePicture(r);
                });
                Log.i(TAG, "CONNECTED after " + (System.nanoTime() - startNs) / 1000000 + " ms codec=" + codecName()
                    + " attempt=" + my);
                boolean first;
                synchronized (this) {
                    first = !announced;
                    announced = true;
                }
                ui.post(()->{if(!closed && pendingSize!=null)fitWindow(pendingSize);});
                if (first) ui.post(() -> listener.connected(this));
                // A decoder attached while this connected waits for its first picture from now on; HEVC that already
                // failed (its decoder, before the connection was up) ends this one at once
                if (hevcFailed) d.close();
                else armFirstFrameTimer();
                com.termux.x11.ShareHub hub = com.termux.x11.ShareHub.get(context);
                com.termux.x11.ShareHub.Endpoint clipboard = text -> {
                    if (closed || direct != d || d.control.isClosed()) return false;
                    try {
                        d.records.sendPasteboard(MacPasteboard.encode(text));
                        return true;
                    } catch (java.io.IOException e) {
                        return false;
                    }
                };
                boolean sharing = hub.on();
                try {
                    if (sharing) {
                        d.clipboardChanged = text -> {
                            if (!closed && direct == d) hub.put(text, clipboard);
                        };
                        hub.joinScreen(clipboard, "screen:" + host.id);
                        d.records.send(DirectSession.b(0x15,0,0,1,0,0,0,0));
                    }
                    r.run(reader, 0, this::frame);
                } catch (Exception e) {
                    // The stream itself refused before any picture (an SPS that is not Main, say)
                    mediaFailed = true;
                    throw e;
                } finally {
                    if (sharing) {
                        d.clipboardChanged = null;
                        hub.leave(clipboard);
                    }
                }
            }
        } finally {
            DirectSession ended = transport;
            macEnded = ended != null && ended.macEnded;
            direct = null;
            transport = null;
            receiver = null;
            cancelFirstFrameTimer();
        }
    }

    /** HEVC gave up: the decoder of the screen showing the picture is made again, for H.264, on the same Surface. */
    private void switchToAvc() {
        Surface s;
        PictureListener l;
        synchronized (this) {
            hevc = false;
            s = surface;
            l = shown;
        }
        if (s != null) attach(s, l);
        else releaseDecoder();
    }

    private void calibrate(InetAddress mac) {
        long best = Long.MAX_VALUE;
        try (DatagramSocket sock = new DatagramSocket()) {
            sock.connect(mac, 19593);
            sock.setSoTimeout(250);
            for (int i = 0; i < 20; i++) {
                long start = System.nanoTime();
                byte[] q = ByteBuffer.allocate(12).putInt(0x6d34746d).putLong(start).array();
                sock.send(new DatagramPacket(q, q.length));
                DatagramPacket reply = new DatagramPacket(new byte[20], 20);
                try {
                    sock.receive(reply);
                } catch (SocketTimeoutException | PortUnreachableException e) {
                    if (i >= 3 && best == Long.MAX_VALUE) break;
                    continue;
                }
                long end = System.nanoTime();
                ByteBuffer v = ByteBuffer.wrap(reply.getData());
                if (reply.getLength() == 20 && v.getInt() == 0x6d34746d && v.getLong() == start && end - start < best) {
                    best = end - start;
                    offsetNs = start + best / 2 - v.getLong();
                }
            }
        } catch (IOException e) {
            Log.w(TAG, "clock calibration", e);
        }
        clockCalibrated = best != Long.MAX_VALUE;
        clockRttMs = clockCalibrated ? best / 1e6 : -1;
        Log.i(TAG, "clock minimum RTT ms=" + (clockCalibrated ? String.format(Locale.ROOT, "%.2f", clockRttMs) : "unavailable"));
    }

    private static String decoder() {
        for (MediaCodecInfo i : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!i.isEncoder() && i.isHardwareAccelerated() && Arrays.asList(i.getSupportedTypes()).contains("video/avc"))
                return i.getName();
        }
        throw new IllegalStateException("No hardware AVC decoder");
    }

    private static String stats(ArrayList<Double> v) {
        if (v.isEmpty()) return "n=0";
        ArrayList<Double> s = new ArrayList<>(v);
        Collections.sort(s);
        return String.format(Locale.ROOT, "n=%d p50=%.1f p95=%.1f ms", s.size(), s.get(s.size() / 2),
            s.get((int) ((s.size() - 1) * .95)));
    }

    /** The test numbers, in the log: decoder output rate, receive-to-render and time-bar-to-PixelCopy. */
    public synchronized void summary() {
        Log.i(TAG, String.format(Locale.ROOT,
            "RESULT frames=%d span=%.3fs fps=%.2f phone_rtp_to_callback=[%s] marker_to_pixelcopy=[%s] clock_rtt_ms=%.2f",
            rendered, (lastRenderNs - firstRenderNs) / 1e9,
            Math.max(0, rendered - 1) * 1e9 / Math.max(1, lastRenderNs - firstRenderNs), stats(pipeline), stats(ages), clockRttMs));
    }

    /** Starts a fresh measurement window (the test's 35 seconds). */
    public synchronized void resetStats() {
        rendered = 0;
        firstRenderNs = lastRenderNs = 0;
        pipeline.clear();
        ages.clear();
    }

    /** Called for each time-bar sample the test reads off the screen (ms between drawn on the Mac and seen here). */
    public synchronized void addAge(double ms) {
        ages.add(ms);
    }
}
