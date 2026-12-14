package com.termux.x11;

import io.github.rasulnurmamedow.moonlighthost.MoonlightSender;
import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.security.SecureRandom;
import java.util.Arrays;

/** Control under writeLock. Active video and idle datagrams belong to VideoPump. See receiver/PROTOCOL.md. */
final class UdpSender {
    static final int CAPABILITY = 8, OPEN = 40, READY = 41, STOP = 42;
    static final int PROBE_CAP = 16, PROBE = 43, PATH_OK = 44, START = 45, STATS = 46, HEALTH = 47;

    static final class Retry {
        private long due = Long.MAX_VALUE;
        private int delay = 5;
        void failed(long now) {
            due = now + delay * 1000L;
            delay = Math.min(60, delay * 2);
        }
        boolean due(long now) { return now >= due; }
        void cancel() { due = Long.MAX_VALUE; }
        void reset() { cancel(); delay = 5; }
    }

    // A verified socket awaiting an IDR is not a failed Moonlight transport.
    // Back off across actual connection errors and leave working legacy video alone.
    static final class Profile {
        private int failures;
        private long retryAt, lastFailure;
        void reset() { failures = 0; retryAt = 0; }
        boolean allowed(long now) { return now >= retryAt; }
        void failed(long now, boolean waitingForKey) {
            if (waitingForKey) return;
            if (now - lastFailure >= 30_000) failures = 0;
            lastFailure = now;
            if (++failures >= 2) {
                failures = 0;
                retryAt = now + 30_000;
            }
        }
    }

    static final int MAX_FRAME = 2 << 20;
    private static final int HEADER = 48, CHUNK = 1152, GROUP = 8;
    private static final long TIMEOUT_MS = 500;

    interface Transport {
        int port();
        void connect(int port) throws IOException;
        void send(byte[] data, int length) throws IOException;
        void close();
    }

    static Transport bind(Socket tcp) throws IOException {
        DatagramSocket socket = new DatagramSocket(new InetSocketAddress(tcp.getLocalAddress(), 0));
        return new Transport() {
            final DatagramPacket packet = new DatagramPacket(new byte[0], 0);
            public int port() { return socket.getLocalPort(); }
            public void connect(int port) throws IOException {
                socket.connect(new InetSocketAddress(tcp.getInetAddress(), port));
            }
            public void send(byte[] data, int length) throws IOException {
                packet.setData(data, 0, length);
                socket.send(packet);
            }
            public void close() { socket.close(); }
        };
    }

    private final Transport transport;
    private final int id;
    private final long started;
    private final ByteBuffer packet = ByteBuffer.allocate(HEADER + CHUNK);
    private final byte[] repair = new byte[CHUNK];
    private int sequence, frame;
    private boolean moonlight;
    private MoonlightSender sender;
    void enableMoonlight() { moonlight = true; }
    boolean moonlight() { return moonlight; }
    private long a, b;
    private boolean ready, waitingKey = true, probing;
    private long activeSince, verifiedAt, lastVideo, lastPulse;
    private int pulse;
    private boolean verified, extended;
    private long nextRequest, nextCookie;
    private int refreshes, cookies;
    void extendedProbe() { extended = true; }
    boolean awaitingKey() { return probing && verified; }
    String phase() {
        return ready ? "active" : verified ? "keyframe" : connected ? "cookie" : "ready";
    }
    boolean refreshDue(long now) {
        if (!awaitingKey() || expired(now) || now < nextRequest || refreshes >= 3) return false;
        // The Mac FIR sender coalesces requests for 500 ms after each request.
        nextRequest = now + (++refreshes == 1 ? 600 : 900);
        return true;
    }
    void retryCookie(long now) throws IOException {
        if (!probing || !connected || verified || cookies >= 2 || now < nextCookie || expired(now)) return;
        byte[] cookie = ByteBuffer.allocate(16).putLong(a).putLong(b).array();
        transport.send(cookie, cookie.length);
        nextCookie = now + 350;
        cookies++;
    }

    // PATH_OK proves reachability. Continue the old video until the new path has an IDR.
    boolean verify(byte[] reply, long now) {
        if (!probing || !connected || verified || reply.length != 4 || !matches(reply) || expired(now)) return false;
        verifiedAt = now;
        nextRequest = now + 550;
        verified = true;
        return true;
    }

    boolean startOnKey(boolean key, long now) {
        if (!verified || !probing || !key || expired(now)) return false;
        probing = false;
        activeSince = lastVideo = now;
        ready = true;
        return true;
    }

    // Static Mac desktops may emit nothing. Never disguise a missing frame as idle.
    void idle(long now) throws IOException {
        if (!ready || waitingKey || now - lastVideo < 100 || now - lastPulse < 100) return;
        byte[] beat = ByteBuffer.allocate(24).putLong(a).putLong(b).putInt(frame).putInt(++pulse).array();
        transport.send(beat, beat.length);
        lastPulse = now;
    }

    boolean probing() { return probing; }
    boolean connected() { return connected; }
    boolean stable(long now) { return ready && now - activeSince >= 30000; }
    void probeMode() { probing = true; }
    boolean confirmed(byte[] reply, long now) {
        return verify(reply, now) && startOnKey(true, now);
    }
    private boolean connected;

    UdpSender(Transport transport, int id, long now) {
        this.transport = transport;
        this.id = id;
        started = now;
        sequence = new SecureRandom().nextInt();
    }

    byte[] offer() {
        return ByteBuffer.allocate(6).putInt(id).putShort((short) transport.port()).array();
    }

    boolean matches(byte[] reply) {
        return reply.length >= 4 && ByteBuffer.wrap(reply).getInt() == id;
    }

    boolean accept(byte[] reply, long now) throws IOException {
        if (connected || reply.length != 22 || !matches(reply) || expired(now)) return false;
        ByteBuffer data = ByteBuffer.wrap(reply);
        data.getInt();
        int port = data.getShort() & 65535;
        if (port == 0) return false;
        transport.connect(port);
        a = data.getLong();
        b = data.getLong();
        if (moonlight) sender = new MoonlightSender(a, b, transport::send);
        connected = true;
        if (probing) {
            nextCookie = now + 200;
            byte[] cookie = Arrays.copyOfRange(reply, 6, 22);
            transport.send(cookie, cookie.length);
            transport.send(cookie, cookie.length);
        } else {
            ready = true;
            activeSince = now;
        }
        return true;
    }

    boolean expired(long now) {
        if (ready) return false;
        if (verified) return now - verifiedAt >= (extended ? 3000 : 850);
        return now - started >= (probing ? (extended ? 2200 : 950) : TIMEOUT_MS);
    }
    boolean ready() { return ready; }
    void close() { transport.close(); }
    byte[] stop() { return ByteBuffer.allocate(4).putInt(id).array(); }

    // Read a duplicate so TCP can still send an IDR after a partial UDP write.
    void send(ByteBuffer encoded, long pts, boolean key) throws IOException {
        send(encoded, pts, key, 0);
    }

    void send(ByteBuffer encoded, long pts, boolean key, long now) throws IOException {
        if (!ready || (waitingKey && !key)) return;
        if (sender != null) {
            sender.send(encoded, pts, key, frame + 1);
            frame++;
            lastVideo = now;
            waitingKey = false;
            return;
        }
        ByteBuffer data = encoded.duplicate();
        int size = data.remaining();
        if (size <= 0 || size > MAX_FRAME) throw new IOException("invalid UDP frame size");
        int count = (size + CHUNK - 1) / CHUNK;
        for (int first = 0; first < count; first += GROUP) {
            int end = Math.min(count, first + GROUP);
            // Bound parity overhead on small desktop updates. No padding packet for tiny tails.
            boolean protect = end - first >= 4;
            if (protect) Arrays.fill(repair, (byte) 0);
            for (int i = first; i < end; i++) {
                int n = Math.min(CHUNK, data.remaining());
                header(i == count - 1 ? 224 : 96, i, size, pts, key);
                data.get(packet.array(), HEADER, n);
                if (protect) {
                    for (int j = 0; j < n; j++) repair[j] ^= packet.array()[HEADER + j];
                }
                transport.send(packet.array(), HEADER + n);
            }
            if (protect) {
                header(97, first, size, pts, key);
                System.arraycopy(repair, 0, packet.array(), HEADER, CHUNK);
                transport.send(packet.array(), HEADER + CHUNK);
            }
        }
        lastVideo = now;
        frame++;
        waitingKey = false;
    }

    private void header(int type, int index, int size, long pts, boolean key) {
        packet.clear();
        packet.put((byte) 0x80).put((byte) type).putShort((short) sequence++).putInt((int) (pts * 9 / 100));
        packet.putInt((int) a).putLong(a).putLong(b).putInt(frame).putInt(size).putLong(pts);
        packet.putShort((short) index).put((byte) (key ? 2 : 0)).put((byte) 0);
    }
}
