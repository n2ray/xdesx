package io.github.n2ray.xdesx.video;

import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import org.junit.Test;
import static org.junit.Assert.*;

public class AudioLaneTest {
    private static VideoWire keys() throws Exception {
        String nonce = String.format("%064d", 3);
        return new VideoWire("test", nonce, nonce);
    }

    private static final class Collect implements AudioLane.Sink {
        final LinkedBlockingQueue<Long> received = new LinkedBlockingQueue<>();
        final LinkedBlockingQueue<byte[]> reports = new LinkedBlockingQueue<>();
        public boolean offer(byte[] data, long pts, boolean mapped) {
            assertTrue(mapped);
            return received.offer(pts);
        }
        public void feedback(byte[] data) { reports.offer(data); }
    }

    @Test public void domainsAreIndependent() throws Exception {
        VideoWire k = keys();
        byte[] body = {1,2,3};
        byte[] packet = k.audio(3, 11).seal(ByteBuffer.wrap(body), 0, 0).array();
        assertNull(k.audio(4, 11).open(packet, packet.length, 0, 0));
        assertNull(k.audio(3, 12).open(packet, packet.length, 0, 0));
        VideoWire peer = keys().audio(3, 11);
        assertArrayEquals(body, peer.open(packet, packet.length, 0, 0));
        assertNull(peer.open(packet, packet.length, 0, 0));
    }

    @Test public void proofBeforeSwitchThenRecoverOneLostUnitAndFallBackOnSilence() throws Exception {
        InetAddress local = InetAddress.getLoopbackAddress();
        try (ServerSocket server = new ServerSocket(0, 1, local);
             Socket phone = new Socket(local, server.getLocalPort());
             Socket receiver = server.accept()) {
            long[] now = {1_000_000_000L};
            AudioLane.Sender tx = new AudioLane.Sender(phone, keys(), 3, () -> now[0]);
            byte[] data = {7};
            ByteBuffer start = ByteBuffer.wrap(tx.send(data, 10, true));
            assertEquals(3, start.getInt());
            long run = start.getLong();
            Collect sink = new Collect();
            AudioLane.Receiver rx = new AudioLane.Receiver(receiver, keys(), 3, run, sink);
            try {
                assertTrue(rx.tcp(start.getInt(), data, start.getLong(), true));
                rx.start();
                tx.feedback(sink.reports.poll(2, TimeUnit.SECONDS));
                assertNotNull(tx.send(data, 20, true));
                assertTrue(rx.tcp(2, data, 20, true));
                byte[] firstProof = sink.reports.poll(2, TimeUnit.SECONDS);
                tx.feedback(firstProof);
                assertNull(tx.send(data, 30, true));
                for (long time : new long[]{10,20,30})
                    assertEquals(Long.valueOf(time), sink.received.poll(2, TimeUnit.SECONDS));
                // Datagram 4 is lost. Datagram 5 repeats its audio and PTS.
                byte[] duplicate = ByteBuffer.allocate(28).putInt(5)
                        .putLong(50).put((byte)1).putShort((short)1).put((byte)7)
                        .putLong(40).put((byte)1).putShort((short)1).put((byte)7).array();
                assertTrue(rx.accept(duplicate));
                assertTrue(rx.accept(duplicate));
                assertTrue(rx.tcp(4, data, 40, true));
                assertEquals(Long.valueOf(40), sink.received.poll());
                assertEquals(Long.valueOf(50), sink.received.poll());
                assertTrue(sink.received.isEmpty());
                now[0] += 190_000_000L;
                assertNotNull(tx.send(data, 40, true));
                assertFalse(tx.usingTcpFallback());
                tx.feedback(firstProof);
                assertNotNull(tx.send(data, 50, true));
                tx.feedback(sink.reports.poll(2, TimeUnit.SECONDS));
                assertNull(tx.send(data, 60, true));
                // Keep sending but withhold feedback. This is a genuine timeout.
                for (int i = 7; i <= 24; i++) {
                    now[0] += 10_000_000L;
                    assertNull(tx.send(data, i * 10, true));
                }
                now[0] += 10_000_000L;
                assertNotNull(tx.send(data, 250, true));
                assertTrue(tx.usingTcpFallback());
                // Old ACKs, including a previous probe echo, cannot reactivate UDP.
                now[0] += 490_000_000L;
                assertNotNull(tx.send(data, 260, true));
                now[0] += 10_000_000L;
                assertNotNull(tx.send(data, 270, true));
                tx.feedback(firstProof);
                assertNotNull(tx.send(data, 280, true));
                assertTrue(tx.usingTcpFallback());
                for (;;) {
                    byte[] report = sink.reports.poll(2, TimeUnit.SECONDS);
                    assertNotNull(report);
                    tx.feedback(report);
                    if (ByteBuffer.wrap(report).getInt(14) == ~27) break;
                }
                assertNull(tx.send(data, 290, true));
                assertFalse(tx.usingTcpFallback());
                assertEquals(1, tx.resumes);
                assertEquals(1, tx.failures);
                assertEquals(3, ByteBuffer.wrap(start.array()).getInt());
                tx.close();
                assertNotNull(tx.send(data, 300, true));
            } finally {
                tx.close();
                rx.close();
                rx.join(2000);
                assertFalse(rx.isAlive());
            }
        }
    }
}
