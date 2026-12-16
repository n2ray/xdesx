package com.termux.x11;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

import static com.termux.x11.TransportCheck.check;

/** A slow UDP target must not stall capture, re-use producer memory or break the reference chain. */
public final class VideoPumpCheck implements UdpSender.Transport {
    private final CountDownLatch blocked = new CountDownLatch(1), resume = new CountDownLatch(1);
    private final LinkedBlockingQueue<Integer> received = new LinkedBlockingQueue<>();
    private boolean fail;
    private final UdpSender sender = new UdpSender(this, 17, 100);
    private final VideoPump pump = new VideoPump(sender, null, 60);

    public int port() { return 60001; }
    public void connect(int port) {}
    public void close() { resume.countDown(); }

    public void send(byte[] data, int length) throws IOException {
        blocked.countDown();
        try {
            if (!resume.await(3, TimeUnit.SECONDS)) throw new IOException("unexpected producer stall");
        } catch (InterruptedException e) { throw new IOException(e); }
        if (fail) throw new IOException("injected send failure");
        received.offer(length == 24 ? -1 : ByteBuffer.wrap(data).getInt(48));
    }

    private void offer(int n, int flags) {
        ByteBuffer data = ByteBuffer.allocateDirect(8);
        data.position(4);
        data.putInt(4, n);
        pump.offer(data, n, flags);
        check(data.position() == 4);
        data.putInt(4, 999);
    }

    private void start() throws Exception {
        byte[] ready = ByteBuffer.allocate(22).putInt(17).putShort((short)60002).putLong(11).putLong(22).array();
        check(sender.accept(ready, 101));
        pump.setDaemon(true);
        pump.start();
        offer(1, 2);
        check(blocked.await(2, TimeUnit.SECONDS));
    }

    private void stop() throws Exception {
        pump.shutdown();
        sender.close();
        pump.join(2000);
        check(!pump.isAlive());
    }

    private void pressure() throws Exception {
        start();
        for (int i = 2; i <= 81; i++) offer(i, 0);
        check(!pump.refreshDue(System.nanoTime()));
        VideoPump.Stats stats = pump.drain();
        check(stats.depth == VideoPump.CAPACITY && stats.dropped == 80);
        resume.countDown();
        check(received.poll(2, TimeUnit.SECONDS) == 1);
        long deadline = System.nanoTime() + 2_000_000_000L;
        while (!pump.refreshDue(System.nanoTime())) {
            check(System.nanoTime() < deadline);
            Thread.sleep(1);
        }
        check(!pump.refreshDue(System.nanoTime()));
        offer(82, 0);
        offer(83, 2);
        offer(84, 0);
        check(received.poll(2, TimeUnit.SECONDS) == 83);
        check(received.poll(2, TimeUnit.SECONDS) == 84);
        check(!pump.refreshDue(System.nanoTime() + 1_000_000_000L));
        for (int i = 0; i < 50 && received.isEmpty(); i++) {
            pump.pulse(System.nanoTime() / 1_000_000 + 200);
            Thread.sleep(5);
        }
        check(received.poll(1, TimeUnit.SECONDS) == -1);
        stop();
        check(pump.failure == null);
    }

    private void expired() throws Exception {
        start();
        offer(2, 0);
        // Reproduce a network write spanning many display intervals.
        Thread.sleep(150);
        resume.countDown();
        check(received.poll(2, TimeUnit.SECONDS) == 1);
        long deadline = System.nanoTime() + 1_000_000_000L;
        while (!pump.refreshDue(System.nanoTime())) {
            check(System.nanoTime() < deadline);
            Thread.sleep(1);
        }
        check(received.isEmpty());
        offer(3, 2);
        check(received.poll(2, TimeUnit.SECONDS) == 3);
        stop();
        check(pump.drain().dropped == 1);
    }

    private void replace() throws Exception {
        start();
        offer(2, 0);
        offer(3, 0);
        offer(4, 2);
        resume.countDown();
        check(received.poll(2, TimeUnit.SECONDS) == 1);
        check(received.poll(2, TimeUnit.SECONDS) == 4);
        stop();
        check(pump.drain().dropped == 2);
    }

    private void revoke() throws Exception {
        start();
        offer(2, 0);
        stop();
        check(received.size() <= 1 && pump.failure == null);
    }

    private void failure() throws Exception {
        start();
        fail = true;
        resume.countDown();
        pump.join(2000);
        check(pump.failure instanceof IOException);
        stop();
    }

    public static void main(String[] args) throws Exception {
        check(VideoPump.spacing(30) == 15_000_000L && VideoPump.spacing(60) == 15_000_000L);
        check(VideoPump.spacing(90) == 9_111_111L && VideoPump.spacing(120) == 6_333_333L);
        check(VideoPump.spacing(Integer.MAX_VALUE) == VideoPump.spacing(120));
        new VideoPumpCheck().pressure();
        new VideoPumpCheck().replace();
        new VideoPumpCheck().expired();
        new VideoPumpCheck().revoke();
        new VideoPumpCheck().failure();
        AudioPacer a = new AudioPacer();
        check(a.delay(1) == 0);
        a.sent(1);
        check(a.delay(5_000_001L) == 0 && a.delay(500_001L) == 3_500_000L);
        check(a.delay(1_000_000_000L) == 0);
        System.out.println("UDP writer backpressure, IDR recovery, idle, revocation, failure and audio pacing OK");
    }
}
