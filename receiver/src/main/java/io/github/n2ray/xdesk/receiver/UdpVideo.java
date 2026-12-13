package io.github.n2ray.xdesk.receiver;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;

/** A single offer, scoped to one TCP connection and video format. */
final class UdpVideo extends Thread {
    static final int CAPABILITY = 0x08, OPEN = 40, READY = 41, STOP = 42;
    static final long STALL_NS = 500_000_000L;
    private final DatagramSocket socket;
    private final RtpVideo frames;
    private final Runnable fallback;
    private volatile boolean closing;

    UdpVideo(Socket tcp, int port, long a, long b, RtpVideo.Sink sink, Runnable fallback) throws IOException {
        super("video-udp");
        frames = new RtpVideo(a, b, sink);
        this.fallback = fallback;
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

    static void read(Source source, RtpVideo frames, Clock clock) throws IOException {
        byte[] bytes = new byte[RtpVideo.HEADER + RtpVideo.CHUNK + 1];
        DatagramPacket packet = new DatagramPacket(bytes, bytes.length);
        ByteBuffer data = ByteBuffer.wrap(bytes);
        long progress = clock.now();
        while (true) {
            int before = frames.delivered;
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
            if (before != frames.delivered) progress = now;
            if (now - progress >= STALL_NS) return;
        }
    }

    @Override public void run() {
        try {
            read(socket::receive, frames, System::nanoTime);
        } catch (IOException e) {
            // Closing the socket interrupts receive. Other failures must restore TCP.
        } finally {
            socket.close();
            if (!closing) fallback.run();
        }
    }

    // Only the TCP reader calls this. Return decoder ownership before any TCP frame or format change.
    String finish() {
        closing = true;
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
