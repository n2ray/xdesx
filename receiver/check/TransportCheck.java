package com.termux.x11;

import io.github.n2ray.xdesk.receiver.Peer;
import io.github.n2ray.xdesx.video.VideoWire;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Random;

public final class TransportCheck implements UdpSender.Transport {
    final ArrayList<byte[]> packets = new ArrayList<>();
    boolean closed;
    public int port() { return 60001; }
    public void connect(int port) { check(port == 60002); }
    public void close() { closed = true; }
    public void send(byte[] data, int size) {
        check(size == 16 || size == 24 || (size <= 1200 && size > 48));
        packets.add(Arrays.copyOf(data, size));
    }
    static void check(boolean ok) { if (!ok) throw new AssertionError(); }

    public static void main(String[] args) throws Exception {
        TransportCheck link = new TransportCheck();
        UdpSender tx = new UdpSender(link, 17, 100);
        ByteBuffer offer = ByteBuffer.wrap(tx.offer());
        check(offer.getInt() == 17 && (offer.getShort() & 65535) == 60001);
        byte[] ready = ByteBuffer.allocate(22).putInt(17).putShort((short)60002).putLong(11).putLong(22).array();
        check(!tx.expired(599) && tx.expired(600) && !tx.accept(ready, 600));
        check(!tx.accept(new byte[22], 101) && tx.accept(ready, 102) && !tx.accept(ready, 103));
        check(!tx.expired(1000));
        UdpSender.Retry retry = new UdpSender.Retry();
        check(!retry.due(5000));
        for (int seconds : new int[]{5, 10, 20, 40, 60, 60}) {
            retry.failed(123);
            check(!retry.due(122 + seconds * 1000) && retry.due(123 + seconds * 1000));
            retry.cancel();
        }
        retry.reset();
        retry.failed(500);
        check(retry.due(5500));
        UdpSender probe = new UdpSender(link, 17, 100);
        probe.probeMode();
        check(!probe.confirmed(tx.stop(), 101));
        check(probe.accept(ready, 102) && !probe.ready());
        check(link.packets.size() == 2 && Arrays.equals(link.packets.get(0), Arrays.copyOfRange(ready, 6, 22)));
        link.packets.clear();
        probe.send(ByteBuffer.allocate(50), 0, true);
        check(link.packets.isEmpty() && !probe.confirmed(new byte[4], 103));
        check(probe.verify(tx.stop(), 103) && probe.probing() && !probe.ready());
        check(!probe.startOnKey(false, 104));
        check(probe.startOnKey(true, 104) && probe.ready() && !probe.probing());
        probe.idle(1000);
        check(link.packets.isEmpty());
        probe.send(ByteBuffer.allocate(10), 123, true, 1000);
        probe.idle(1099);
        check(link.packets.size() == 1);
        probe.idle(1100);
        ByteBuffer beat = ByteBuffer.wrap(link.packets.get(1));
        check(beat.getLong() == 11 && beat.getLong() == 22 && beat.getInt() == 1 && beat.getInt() == 1);
        UdpSender late = new UdpSender(link, 17, 100);
        late.probeMode();
        check(late.accept(ready, 700) && late.verify(tx.stop(), 800));
        check(late.expired(1650) && !late.startOnKey(true, 1650));
        link.packets.clear();
        check(!probe.stable(30103) && probe.stable(30104));
        check(!probe.confirmed(tx.stop(), 105));
        UdpSender extended = new UdpSender(link, 17, 100);
        extended.probeMode();
        extended.extendedProbe();
        check(!extended.expired(2299) && extended.expired(2300));
        check(extended.accept(ready, 1100));
        extended.retryCookie(1299);
        check(link.packets.size() == 2);
        extended.retryCookie(1300);
        extended.retryCookie(1650);
        extended.retryCookie(2000);
        check(link.packets.size() == 4 && Arrays.equals(link.packets.get(0), link.packets.get(3)));
        check(extended.verify(tx.stop(), 2100));
        check(!extended.refreshDue(2649) && extended.refreshDue(2650));
        check(!extended.refreshDue(3249) && extended.refreshDue(3250));
        check(extended.refreshDue(4150) && !extended.refreshDue(5050));
        check(!extended.startOnKey(false, 5060) && extended.awaitingKey());
        check(extended.expired(5100) && extended.startOnKey(true, 5099));
        check(!extended.awaitingKey() && !extended.refreshDue(6000));
        UdpSender.Profile profile = new UdpSender.Profile();
        for (int i = 0; i < 10; i++) profile.failed(i, true);
        check(profile.allowed(10));
        profile.failed(100, false);
        check(profile.allowed(101));
        profile.failed(200, false);
        check(!profile.allowed(30199) && profile.allowed(30200));
        profile.failed(30201, false);
        profile.failed(60201, false);
        check(profile.allowed(60201));
        profile.failed(60202, false);
        profile.reset();
        check(profile.allowed(60203));
        link.packets.clear();
        Peer rx = new Peer();
        Random random = new Random(101);
        long pts = 123456789012L;
        tx.send(ByteBuffer.allocate(50), pts, false);
        check(link.packets.isEmpty());
        for (int i = 0; i < 250; i++) {
            rx.expected = new byte[i == 0 ? 2 << 20 : 1 + random.nextInt(55000)];
            random.nextBytes(rx.expected);
            ByteBuffer input = ByteBuffer.allocateDirect(rx.expected.length + 7);
            input.position(7);
            input.put(rx.expected).position(7);
            tx.send(input, pts, i == 0);
            check(input.position() == 7);
            // Lose the first data fragment of each protected group. Shuffle across groups.
            int parts = (rx.expected.length + 1151) / 1152;
            Collections.shuffle(link.packets, random);
            for (byte[] p : link.packets) {
                int index = ByteBuffer.wrap(p).getShort(44) & 65535;
                if ((p[1] & 127) == 96 && index % 8 == 0 && parts - index >= 4) continue;
                rx.receive(p);
            }
            link.packets.clear();
            check(rx.count == i + 1 && rx.requests == 0);
        }
        rx.expected = new byte[9000];
        tx.send(ByteBuffer.wrap(rx.expected), pts, false);
        for (int i = 2; i < link.packets.size(); i++) rx.receive(link.packets.get(i));
        rx.expire();
        check(rx.count == 250 && rx.requests > 0);
        link.packets.clear();
        tx.send(ByteBuffer.wrap(rx.expected), pts, true);
        for (byte[] p : link.packets) rx.receive(p);
        check(rx.count == 251 && ByteBuffer.wrap(tx.stop()).getInt() == 17);
        String nonce = String.format("%064d", 3);
        VideoWire seal = new VideoWire("test", nonce, nonce);
        rx.wire = new VideoWire("test", nonce, nonce);
        seal.format(VideoWire.HEVC, 1920, 1080, 3, false);
        rx.wire.format(VideoWire.HEVC, 1920, 1080, 3, false);
        for (int i=0; i<120; i++) {
            if (i == 60) {
                seal.format(VideoWire.AVC, 1920, 1080, 4, true);
                rx.wire.format(VideoWire.AVC, 1920, 1080, 4, true);
            }
            link.packets.clear();
            rx.expected = new byte[25000];
            random.nextBytes(rx.expected);
            tx.send(seal.seal(ByteBuffer.wrap(rx.expected), pts, i%60==0 ? 2 : 0), pts, i%60==0);
            link.packets.remove(0);
            Collections.shuffle(link.packets, random);
            for (byte[] p : link.packets) rx.receive(p);
            check(rx.count == 252+i);
        }
        tx.close();
        check(link.closed);
        System.out.println("UDP sender/receiver round trip OK");
    }
}
