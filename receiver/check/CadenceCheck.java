package com.termux.x11;

import java.nio.ByteBuffer;
import java.util.concurrent.locks.LockSupport;

import static com.termux.x11.TransportCheck.check;

/** Optional real-time queue benchmark. No encoder, network or display latency is measured here. */
public final class CadenceCheck {
    public static void main(String[] args) throws Exception {
        for (int fps : new int[]{60, 90, 120}) measure(fps);
    }

    private static void measure(int fps) throws Exception {
        UdpSender sender = new UdpSender(new UdpSender.Transport() {
            public void connect(int port) {}
            public int port() { return 60001; }
            public void close() {}
            public void send(byte[] data, int length) {}
        }, 17, 100);
        check(sender.accept(ByteBuffer.allocate(22).putInt(17).putShort((short)60002)
                .putLong(11).putLong(22).array(), 101));
        VideoPump pump = new VideoPump(sender, null, fps);
        pump.start();
        int count = fps * 3;
        try {
            long start = System.nanoTime();
            for (int i = 0; i < count; i++) {
                long deadline = start + i * 1_000_000_000L / fps;
                long left;
                while ((left = deadline - System.nanoTime()) > 0) LockSupport.parkNanos(left);
                boolean key = i == 0 || pump.refreshDue(System.nanoTime());
                pump.offer(ByteBuffer.allocate(128), i * 1_000_000L / fps, key ? 2 : 0);
            }
            Thread.sleep(150);
            VideoPump.Stats s = pump.drain();
            System.out.println(fps + " Hz submitted=" + count + " sent=" + s.sent
                    + " dropped=" + s.dropped + " peak_depth=" + s.depth);
        } finally {
            pump.shutdown();
            sender.close();
            pump.join(2000);
        }
        check(!pump.isAlive() && pump.failure == null);
    }
}
