// SPDX-License-Identifier: GPL-3.0-only
package io.github.rasulnurmamedow.moonlighthost;

import java.io.Closeable;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** Embedded Moonlight media channel. Xdesx owns pairing, transport and input. */
public final class Moonlight {
    public static final int MAX_FRAME = 4 * 255 * 1152 - 16;
    public static final boolean AVAILABLE;
    static {
        boolean loaded = false;
        try {
            System.loadLibrary("moonlighthost");
            loaded = true;
        } catch (LinkageError ignored) { }
        AVAILABLE = loaded;
    }
    private Moonlight() {}

    public static final class Receiver implements Closeable {
        private long handle = openQueue();
        public final byte[] data = new byte[MAX_FRAME + 16];
        private final ByteBuffer header = ByteBuffer.wrap(data);
        public int frame, flags, recovered;
        public long pts;

        public Receiver() {
            if (handle == 0) throw new IllegalStateException("Moonlight queue unavailable");
        }

        /** Check the path cookie before calling. 0 invalid, 1 incomplete, otherwise sealed AU size. */
        public int packet(byte[] wire) {
            int n = push(handle, wire, data);
            if (n <= 1) return n;
            frame = ByteBuffer.wrap(wire).order(ByteOrder.LITTLE_ENDIAN).getInt(36);
            flags = data[3] == 2 ? 2 : 0;
            pts = header.getLong(8);
            recovered = repaired(handle);
            System.arraycopy(data, 16, data, 0, n - 16);
            return n - 16;
        }
        public void close() {
            closeQueue(handle);
            handle = 0;
        }
    }

    public static final int PCM_BYTES = 960; // 5 ms, 48 kHz, stereo S16LE
    public static final class AudioEncoder implements Closeable {
        private final OpusEncoderJni encoder = new OpusEncoderJni(48000, 2, 128000);
        private final short[] samples = new short[480];
        public int encode(byte[] pcm, byte[] out) {
            ByteBuffer.wrap(pcm).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(samples);
            return encoder.encode(samples, 240, out);
        }
        public void close() { encoder.destroy(); }
    }

    public static final class AudioDecoder implements Closeable {
        private long handle = openAudio();
        public boolean decodeFrame(byte[] encoded, int len, byte[] pcm) {
            return decode(handle, encoded, len, pcm);
        }
        public void close() {
            closeAudio(handle);
            handle = 0;
        }
    }

    private static native long openQueue();
    private static native void closeQueue(long handle);
    private static native int push(long handle, byte[] wire, byte[] data);
    private static native int repaired(long handle);
    private static native long openAudio();
    private static native void closeAudio(long handle);
    private static native boolean decode(long handle, byte[] in, int len, byte[] pcm);
}
