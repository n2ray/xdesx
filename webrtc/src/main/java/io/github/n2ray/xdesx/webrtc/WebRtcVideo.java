package io.github.n2ray.xdesx.webrtc;

import java.nio.ByteBuffer;

/** The picture to one browser over WebRTC, see rtc.h. Not thread safe. */
public final class WebRtcVideo {
    public static final int OPEN = 1, CLOSED = 2, KEY = 4;

    private static boolean loaded;
    private long handle;
    private ByteBuffer joined = ByteBuffer.allocateDirect(1 << 20);

    /** address: this phone's, where the browser reached it. Null when WebRTC does not work here. */
    public static synchronized WebRtcVideo open(String address, boolean hevc) {
        try {
            if (!loaded) System.loadLibrary("xdeskrtc");
            loaded = true;
        } catch (UnsatisfiedLinkError e) {
            return null;
        }
        long h = open0(address, hevc);
        return h == 0 ? null : new WebRtcVideo(h);
    }

    private WebRtcVideo(long handle) { this.handle = handle; }

    /** SDP for the browser, or null. */
    public String offer() { return offer0(handle); }
    public boolean answer(String sdp) { return answer0(handle, sdp); }
    /** OPEN and CLOSED as they are, KEY once for each time the browser asked for a key frame. */
    public int state() { return state0(handle); }

    /** An encoder's direct buffer, with the codec config in front of a key frame (null for others). */
    public boolean send(byte[] config, ByteBuffer frame, long ptsUs) {
        ByteBuffer data = frame;
        if (config != null) {
            int size = config.length + frame.remaining();
            if (joined.capacity() < size) joined = ByteBuffer.allocateDirect(size * 2);
            joined.clear();
            joined.put(config).put(frame.duplicate()).flip();
            data = joined;
        }
        // The page finds the frame again by this, see rtpClock in xdesx.js
        return send0(handle, data, data.position(), data.remaining(), (int) (ptsUs * 9 / 100));
    }

    public void close() {
        if (handle != 0) close0(handle);
        handle = 0;
    }

    private static native long open0(String address, boolean hevc);
    private static native String offer0(long handle);
    private static native boolean answer0(long handle, String sdp);
    private static native int state0(long handle);
    private static native boolean send0(long handle, ByteBuffer data, int offset, int size, int clock);
    private static native void close0(long handle);
}
