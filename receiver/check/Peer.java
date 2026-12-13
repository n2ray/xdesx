package io.github.n2ray.xdesk.receiver;

import java.nio.ByteBuffer;
import java.util.Arrays;

public final class Peer implements RtpVideo.Sink {
    private final RtpVideo video = new RtpVideo(11, 22, this);
    public byte[] expected;
    public int count, requests;
    public void receive(byte[] data) { video.packet(ByteBuffer.wrap(data), 0); }
    public void expire() { video.tick(21_000_000); }
    public boolean frame(long pts, int flags, byte[] data, int length) {
        if (!Arrays.equals(expected, Arrays.copyOf(data, length)) || pts != 123456789012L)
            throw new AssertionError("corrupt access unit");
        count++;
        return false;
    }
    public void requestKey() { requests++; }
}
