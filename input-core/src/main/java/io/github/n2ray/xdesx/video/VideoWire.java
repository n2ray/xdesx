package io.github.n2ray.xdesx.video;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/** One direction, one authenticated pairing handshake. Encrypt before RTP fragmentation and FEC. */
public final class VideoWire {
    public static final int CAP = 32, STATUS = 48, TIMING = 49;
    public static final int DECODER_STALL = 3, DIAGNOSTICS = 51;
    public static final int OPTIONS = 50, DIRECT_UDP = 1, DESKTOP_CURSOR = 2;
    public static final int MOONLIGHT = 4, OPUS_CAP = 8, MOONLIGHT_PROBE = 52, OPUS = 53;
    public static final int EXTENDED_PROBE = 16, PLAYBACK = 54, PIPELINE = 55;
    public static final int MAC_AUDIO_CAP = 32, MAC_AUDIO = 56, AV_SYNC = 57;
    public static final int AUDIO_UDP_CAP = 64, CURSOR_TIME_CAP = 128;
    public static final int AUDIO_START = 58, AUDIO_FEEDBACK = 59, CURSOR_TIME = 60, CURSOR_ACK = 61;
    public static final int LINUX_AUDIO = 62, LINUX_OPUS_CAP = 1; // second OPTIONS byte
    public static final int MAX_MAC_AU = 4096;
    public static final int AVC = 0x68323634, HEVC = 0x68323635;
    public static final int DIRECT = 1, FORMAT_SIZE = 13;
    private final SecretKeySpec key;
    private long counter;
    private byte[] format;

    public VideoWire(String token, String phone, String receiver) throws IOException {
        if (token == null || token.isEmpty() || phone.length() != 64 || receiver.length() != 64)
            throw new IOException("missing video session key");
        try {
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(token.getBytes(StandardCharsets.UTF_8), "HmacSHA256"));
            key = new SecretKeySpec(mac.doFinal(("xdesx-video-v1\n" + phone + "\n" + receiver)
                    .getBytes(StandardCharsets.UTF_8)), "AES");
        } catch (GeneralSecurityException e) { throw new IOException(e); }
    }

    // Each audio run has its own key and packet counter, independent of video and of reconnects.
    VideoWire audio(int epoch, long run) throws IOException {
        try {
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(key.getEncoded(), "HmacSHA256"));
            mac.update("xdesx-audio-v1".getBytes(StandardCharsets.UTF_8));
            byte[] context = ByteBuffer.allocate(12).putInt(epoch).putLong(run).array();
            return new VideoWire(new SecretKeySpec(mac.doFinal(context), "AES"), context);
        } catch (GeneralSecurityException e) { throw new IOException(e); }
    }

    private VideoWire(SecretKeySpec key, byte[] format) {
        this.key = key;
        this.format = format;
    }

    public synchronized byte[] format(int codec, int w, int h, int id, boolean direct) {
        format = ByteBuffer.allocate(FORMAT_SIZE).putInt(codec).putShort((short)w).putShort((short)h)
                .putInt(id).put((byte)(direct ? DIRECT : 0)).array();
        return format;
    }

    private Cipher cipher(int mode, long index, long pts, int flags) throws GeneralSecurityException {
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
        byte[] iv = ByteBuffer.allocate(12).putInt(1).putLong(index).array();
        c.init(mode, key, new GCMParameterSpec(128, iv));
        c.updateAAD(format);
        c.updateAAD(ByteBuffer.allocate(9).putLong(pts).put((byte)flags).array());
        return c;
    }

    public synchronized ByteBuffer seal(ByteBuffer bytes, long pts, int flags) throws IOException {
        if (format == null || counter == Long.MAX_VALUE) throw new IOException("invalid video epoch");
        try {
            ByteBuffer result = ByteBuffer.allocate(bytes.remaining() + 24).putLong(++counter);
            cipher(Cipher.ENCRYPT_MODE, counter, pts, flags).doFinal(bytes.duplicate(), result);
            result.flip();
            return result;
        } catch (GeneralSecurityException e) { throw new IOException(e); }
    }

    /** The reassembler delivers in frame order. A bad tag must never advance the replay counter. */
    public synchronized byte[] open(byte[] bytes, int size, long pts, int flags) {
        if (format == null || size < 24 || size > bytes.length) return null;
        long index = ByteBuffer.wrap(bytes).getLong();
        if (index <= counter) return null;
        try {
            byte[] plain = cipher(Cipher.DECRYPT_MODE, index, pts, flags).doFinal(bytes, 8, size - 8);
            counter = index;
            return plain;
        } catch (GeneralSecurityException e) { return null; }
    }
}
