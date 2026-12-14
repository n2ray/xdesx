package io.github.n2ray.xdesk.receiver;

import java.nio.ByteBuffer;
import java.util.Arrays;

public final class Peer implements RtpVideo.Sink {
    private final RtpVideo video = new RtpVideo(11, 22, this);
    public byte[] expected;
    public io.github.n2ray.xdesx.video.VideoWire wire;
    public int count, requests;
    public void moonlight() { video.enableMoonlight(); video.allowIdle(); }
    public void close() { video.close(); }
    public int repaired() { return video.recovered; }
    public int lost() { return video.losses; }
    public boolean idle(byte[] pulse) { return video.idle(ByteBuffer.wrap(pulse)); }
    public void receive(byte[] data) { video.packet(ByteBuffer.wrap(data), 0); }
    public void expire() { video.tick(21_000_000); }
    public boolean frame(long pts, int flags, byte[] data, int length) {
        byte[] plain = wire == null ? Arrays.copyOf(data, length) : wire.open(data, length, pts, flags);
        if (!Arrays.equals(expected, plain) || pts != 123456789012L)
            throw new AssertionError("corrupt access unit");
        count++;
        return false;
    }
    public void requestKey() { requests++; }
}
