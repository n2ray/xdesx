package io.github.n2ray.xdesk.receiver;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ArrayBlockingQueue;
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
            socket.setReceiveBufferSize(4 << 20);
            socket.setSoTimeout(10);
        } catch (IOException | RuntimeException e) {
            socket.close();
            throw e;
        }
    }

    void enableMoonlight() {
        try { frames.enableMoonlight(); }
        catch (RuntimeException | LinkageError e) { socket.close(); throw e; }
    }

    void allowIdle() { frames.allowIdle(); }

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
        long deadline = System.nanoTime() + 2_600_000_000L;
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
            // Older senders still cancel their shorter probe by STOP.
            return startVideo.await(4, TimeUnit.SECONDS) && !closing;
        }
        return false;
    }

    static int read(Source source, RtpVideo frames, Clock clock, Feedback feedback) throws IOException {
        byte[] bytes = new byte[RtpVideo.HEADER + RtpVideo.CHUNK + 1];
        DatagramPacket packet = new DatagramPacket(bytes, bytes.length);
        ByteBuffer data = ByteBuffer.wrap(bytes);
        long progress = clock.now(), packetTime = progress, sample = progress, refresh = progress;
        boolean attempted = false, recovering = false, idleProven = false;
        int delivered = 0, repaired = 0, gaps = 0, rejected = 0, skipped = 0, lastReject = 0;
        while (true) {
            int before = frames.delivered, fragments = frames.fragments;
            packet.setLength(bytes.length);
            try {
                source.receive(packet);
                data.clear();
                data.limit(packet.getLength());
                if (packet.getLength() == 24) {
                    if (frames.idle(data)) {
                        progress = packetTime = clock.now();
                        idleProven = true;
                    }
                } else frames.packet(data, clock.now());
            } catch (SocketTimeoutException idle) {
                frames.tick(clock.now());
            }
            long now = clock.now();
            if (fragments != frames.fragments) {
                idleProven = false;
                packetTime = now;
            }
            if (before != frames.delivered) {
                progress = now;
                lastReject = frames.rejected;
                attempted = recovering = false;
            }
            // A busy codec can be reset on its input owner while UDP remains verified.
            // Give the replacement one extra second to accept a fresh independent picture.
            if (!attempted && frames.rejected != lastReject && now - packetTime < STALL_NS
                    && now - progress >= 750_000_000L) {
                attempted = true;
                recovering = frames.recoverDecoder();
                if (recovering) {
                    frames.refresh();
                    refresh = now;
                }
            }
            // Only a fresh cookie + matching completed frame can extend idle grace.
            // A real fragment immediately restores the active-video watchdog.
            if (now - progress >= (idleProven ? STALL_NS : 200_000_000L) && now - refresh >= 150_000_000L) {
                frames.refresh();
                refresh = now;
            }
            int reason = SAMPLE;
            long silence = idleProven ? 2 * STALL_NS : STALL_NS;
            if (now - packetTime >= silence && now - progress >= silence) reason = SILENT;
            else if (now - progress >= (recovering ? 5 : 3) * STALL_NS) reason = frames.rejected != lastReject ? DECODER : INCOMPLETE;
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

    private volatile int dropped;
    int drops() { return dropped; }

    // Only the socket reader touches receive(). Codec stalls cannot hold the socket lock.
    // Recycle packet buffers, cap queued bytes and discard stale bursts before decoding.
    private final class Inbox implements Source, Runnable {
        final ArrayBlockingQueue<DatagramPacket> ready = new ArrayBlockingQueue<>(512);
        final ArrayBlockingQueue<DatagramPacket> free = new ArrayBlockingQueue<>(514);
        volatile IOException failure;

        @Override public void run() {
            try {
                while (!closing && !socket.isClosed()) {
                    DatagramPacket p = free.poll();
                    if (p == null) p = new DatagramPacket(new byte[1201], 1201);
                    p.setLength(1201);
                    try {
                        socket.receive(p);
                    } catch (SocketTimeoutException idle) {
                        free.offer(p);
                        continue;
                    }
                    if (!ready.offer(p)) {
                        DatagramPacket old = ready.poll();
                        if (old != null) { free.offer(old); dropped++; }
                        ready.offer(p);
                    }
                }
            } catch (IOException e) { failure = e; }
        }

        public void receive(DatagramPacket target) throws IOException {
            if (closing || socket.isClosed()) throw new IOException("closed");
            if (failure != null) throw failure;
            try {
                DatagramPacket p = ready.poll(4, TimeUnit.MILLISECONDS);
                if (p == null) throw new SocketTimeoutException();
                System.arraycopy(p.getData(), 0, target.getData(), 0, p.getLength());
                target.setLength(p.getLength());
                free.offer(p);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                throw new IOException(e);
            }
        }
    }

    @Override public void run() {
        try {
            if (feedback != null && !probe()) return;
            Inbox inbox = new Inbox();
            Thread reader = new Thread(inbox, "video-socket");
            reader.start();
            try {
                read(inbox, frames, System::nanoTime, feedback);
            } finally {
                socket.close();
                reader.join();
            }
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
        } catch (IOException e) {
            if (!closing && feedback != null) feedback.report(SOCKET, 0, 0, 0, 0, 0);
        } finally {
            socket.close();
            frames.close();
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
