package io.github.n2ray.xdesk.receiver;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** A single offer, scoped to one TCP connection and video format. */
final class UdpVideo extends Thread {
    static final int CAPABILITY = 0x08, OPEN = 40, READY = 41, STOP = 42;
    static final int PROBE_CAP = 16, PROBE = 43, PATH_OK = 44, START = 45, STATS = 46, HEALTH = 47;
    static final int SAMPLE = 0, SILENT = 1, INCOMPLETE = 2, DECODER = 3, SOCKET = 4;
    interface Feedback {
        void pathOk();
        void report(int reason, int delivered, int repaired, int gaps, int rejected, int skipped);
    }
    private final Feedback feedback;
    private final CountDownLatch startVideo = new CountDownLatch(1);
    private final byte[] cookie;
    private volatile boolean validated;
    static final long STALL_NS = 500_000_000L;
    private final DatagramSocket socket;
    private final RtpVideo frames;
    private final Runnable fallback;
    private volatile boolean closing;

    UdpVideo(Socket tcp, int port, long a, long b, RtpVideo.Sink sink, Runnable fallback, Feedback feedback) throws IOException {
        super("video-udp");
        frames = new RtpVideo(a, b, sink);
        this.fallback = fallback;
        this.feedback = feedback;
        cookie = ByteBuffer.allocate(16).putLong(a).putLong(b).array();
        socket = new DatagramSocket(null);
        try {
            socket.bind(new InetSocketAddress(tcp.getLocalAddress(), 0));
            socket.connect(new InetSocketAddress(tcp.getInetAddress(), port));
            socket.setReceiveBufferSize(1 << 20);
            socket.setSoTimeout(10);
        } catch (IOException | RuntimeException e) {
            socket.close();
            throw e;
        }
    }

    int port() {
        return socket.getLocalPort();
    }

    interface Source {
        void receive(DatagramPacket packet) throws IOException;
    }

    interface Clock {
        long now();
    }

    boolean pending() { return feedback != null && startVideo.getCount() != 0; }

    boolean commit() {
        if (!pending() || !validated) return false;
        startVideo.countDown();
        return true;
    }

    private boolean probe() throws IOException, InterruptedException {
        byte[] bytes = new byte[17];
        DatagramPacket packet = new DatagramPacket(bytes, bytes.length);
        long deadline = System.nanoTime() + 1_000_000_000L;
        while (!closing && System.nanoTime() < deadline) {
            packet.setLength(bytes.length);
            try {
                socket.receive(packet);
            } catch (SocketTimeoutException idle) {
                continue;
            }
            if (packet.getLength() != cookie.length) continue;
            int diff = 0;
            for (int i = 0; i < cookie.length; i++) diff |= cookie[i] ^ bytes[i];
            if (diff != 0) continue;
            validated = true;
            feedback.pathOk();
            return startVideo.await(1, TimeUnit.SECONDS) && !closing;
        }
        return false;
    }

    static int read(Source source, RtpVideo frames, Clock clock, Feedback feedback) throws IOException {
        byte[] bytes = new byte[RtpVideo.HEADER + RtpVideo.CHUNK + 1];
        DatagramPacket packet = new DatagramPacket(bytes, bytes.length);
        ByteBuffer data = ByteBuffer.wrap(bytes);
        long progress = clock.now(), packetTime = progress, sample = progress, refresh = progress;
        int delivered = 0, repaired = 0, gaps = 0, rejected = 0, skipped = 0, lastReject = 0;
        while (true) {
            int before = frames.delivered, fragments = frames.fragments;
            packet.setLength(bytes.length);
            try {
                source.receive(packet);
                data.clear();
                data.limit(packet.getLength());
                frames.packet(data, clock.now());
            } catch (SocketTimeoutException idle) {
                frames.tick(clock.now());
            }
            long now = clock.now();
            if (fragments != frames.fragments) packetTime = now;
            if (before != frames.delivered) {
                progress = now;
                lastReject = frames.rejected;
            }
            if (now - progress >= 200_000_000L && now - refresh >= 150_000_000L) {
                frames.refresh();
                refresh = now;
            }
            int reason = SAMPLE;
            if (now - packetTime >= STALL_NS && now - progress >= STALL_NS) reason = SILENT;
            else if (now - progress >= 3 * STALL_NS) reason = frames.rejected != lastReject ? DECODER : INCOMPLETE;
            if (feedback != null && (reason != SAMPLE || now - sample >= 2_000_000_000L)) {
                feedback.report(reason, frames.delivered - delivered, frames.recovered - repaired,
                        frames.losses - gaps, frames.rejected - rejected, frames.skipped - skipped);
                sample = now;
                delivered = frames.delivered;
                repaired = frames.recovered;
                gaps = frames.losses;
                rejected = frames.rejected;
                skipped = frames.skipped;
            }
            if (reason != SAMPLE) return reason;
        }
    }

    @Override public void run() {
        try {
            if (feedback != null && !probe()) return;
            read(socket::receive, frames, System::nanoTime, feedback);
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
        } catch (IOException e) {
            if (!closing && feedback != null) feedback.report(SOCKET, 0, 0, 0, 0, 0);
        } finally {
            socket.close();
            if (!closing) fallback.run();
        }
    }

    // Only the TCP reader calls this. Return decoder ownership before any TCP frame or format change.
    String finish() {
        closing = true;
        startVideo.countDown();
        socket.close();
        boolean interrupted = false;
        while (isAlive()) {
            try {
                join();
            } catch (InterruptedException e) {
                interrupted = true;
            }
        }
        if (interrupted) Thread.currentThread().interrupt();
        return "UDP frames=" + frames.delivered + " repaired=" + frames.recovered + " gaps=" + frames.losses;
    }
}
