package io.github.n2ray.xdesx.video;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.security.SecureRandom;

/** A single direct audio run. A shared sequence orders TCP startup/fallback and authenticated UDP. */
public final class AudioLane {
    private static final int MTU = 1200, OVERHEAD = 24, UNIT_HEADER = 11;
    public static final int HEADER = 25, FEEDBACK = 26;
    private static final long TIMEOUT = 180_000_000L;
    interface Clock { long now(); }

    private static void unit(ByteBuffer b, byte[] data, long pts, boolean mapped) {
        b.putLong(pts).put((byte)(mapped ? 1 : 0)).putShort((short)data.length).put(data);
    }

    public static final class Sender {
        private final VideoWire wire;
        private final Socket control;
        private final Clock clock;
        private long previousSend;
        private final int epoch;
        private final long run = new SecureRandom().nextLong();
        private volatile int port;
        private volatile long ack;
        private volatile boolean closed;
        private volatile DatagramSocket udp;
        private volatile boolean fallback;
        private long retryAt, backoff = 500_000_000L;
        public volatile int failures, resumes;
        private long probed, lastPts;
        private boolean lastMapped;
        private byte[] last;
        private int seq, pendingProof, acknowledged;
        public volatile int sent, recovered, gaps;
        public boolean usingTcpFallback() { return fallback; }

        public Sender(Socket control, VideoWire keys, int epoch) throws IOException {
            this(control, keys, epoch, System::nanoTime);
        }

        Sender(Socket control, VideoWire keys, int epoch, Clock clock) throws IOException {
            this.control = control;
            this.clock = clock;
            this.epoch = epoch;
            wire = keys.audio(epoch, run);
        }

        public synchronized void feedback(byte[] data) {
            if (data.length != FEEDBACK) return;
            ByteBuffer b = ByteBuffer.wrap(data);
            if (b.getInt() != epoch || b.getLong() != run) return;
            int destination = b.getShort() & 65535;
            int number = b.getInt();
            if (destination == 0) return;
            if (number == -1 && port == 0) port = destination;
            if (destination != port || number == -1) return;
            if (pendingProof != 0) {
                if (number != pendingProof) return;
                acknowledged = ~pendingProof;
                pendingProof = 0;
            } else {
                if (number <= acknowledged) return;
                acknowledged = number;
            }
            recovered = b.getInt();
            gaps = b.getInt();
            ack = clock.now();
        }

        public void close() {
            closed = true;
            DatagramSocket s = udp;
            if (s != null) s.close();
        }

        private void retry(long now) {
            failures++;
            fallback = true;
            retryAt = now + backoff;
            backoff = Math.min(4_000_000_000L, backoff * 2);
            DatagramSocket old = udp;
            udp = null;
            if (old != null) old.close();
        }

        // Sole writer is the audio consumer. Return the TCP header when UDP is not usable.
        public byte[] send(byte[] au, long pts, boolean mapped) {
            int number = ++seq;
            int destination = port;
            long now = clock.now();
            if (!closed && destination != 0 && (!fallback || now >= retryAt)) {
                try {
                    // A retry starts a new probe, not a new codec or sequence.
                    // Keep the run key and monotonic encryption counter.
                    if (fallback) retryAt = 0;
                    boolean probe = udp == null || (now - previousSend >= TIMEOUT / 2 && ack != 0);
                    previousSend = now;
                    if (udp == null) {
                        udp = new DatagramSocket(new InetSocketAddress(control.getLocalAddress(), 0));
                        if (closed) { udp.close(); return null; }
                        udp.connect(new InetSocketAddress(control.getInetAddress(), destination));
                    }
                    // No feedback is expected while the source is idle. Prove the path
                    // again on resume and use TCP for the first block in the meantime.
                    if (probe) {
                        synchronized (this) {
                            pendingProof = ~number;
                            ack = 0;
                        }
                        probed = now;
                        packet(ByteBuffer.allocate(4).putInt(~number));
                    }
                    long proof = ack;
                    if (now - (proof == 0 ? probed : proof) > TIMEOUT) {
                        retry(now);
                    } else if (proof != 0 && au.length + UNIT_HEADER + 4 + OVERHEAD <= MTU) {
                        ByteBuffer b = ByteBuffer.allocate(MTU - OVERHEAD).putInt(number);
                        unit(b, au, pts, mapped);
                        if (last != null && b.remaining() >= UNIT_HEADER + last.length)
                            unit(b, last, lastPts, lastMapped);
                        packet(b);
                        last = au;
                        lastPts = pts;
                        lastMapped = mapped;
                        if (fallback) {
                            fallback = false;
                            resumes++;
                        }
                        if (now - probed >= 5_000_000_000L) backoff = 500_000_000L;
                        sent++;
                        return null;
                    }
                } catch (IOException | RuntimeException unavailable) {
                    retry(now);
                }
            }
            // Repeat the last TCP unit in the first UDP packet too, since the sockets
            // can reorder at cutover. The receiver deduplicates by media sequence.
            last = au;
            lastPts = pts;
            lastMapped = mapped;
            return ByteBuffer.allocate(HEADER).putInt(epoch).putLong(run).putInt(number).putLong(pts)
                    .put((byte)(mapped ? 1 : 0)).array();
        }

        private void packet(ByteBuffer b) throws IOException {
            b.flip();
            ByteBuffer sealed = wire.seal(b, 0, 0);
            udp.send(new DatagramPacket(sealed.array(), sealed.remaining()));
        }
    }

    public interface Sink {
        boolean offer(byte[] data, long pts, boolean mapped);
        void feedback(byte[] data);
    }

    public static final class Receiver extends Thread {
        private final int epoch;
        private final long run;
        private final Sink sink;
        private final InetAddress peer;
        private final VideoWire wire;
        private final DatagramSocket udp;
        private int received, recovered, gaps, count;
        private volatile boolean closed;

        public Receiver(Socket control, VideoWire keys, int epoch, long run, Sink sink) throws IOException {
            super("direct-audio-udp");
            this.epoch = epoch;
            this.run = run;
            this.sink = sink;
            peer = control.getInetAddress();
            wire = keys.audio(epoch, run);
            udp = new DatagramSocket(new InetSocketAddress(control.getLocalAddress(), 0));
        }

        private void feedback(int number) {
            sink.feedback(ByteBuffer.allocate(FEEDBACK).putInt(epoch).putLong(run)
                    .putShort((short)udp.getLocalPort()).putInt(number).putInt(recovered).putInt(gaps).array());
        }

        public void close() {
            closed = true;
            udp.close();
        }

        public synchronized boolean tcp(int number, byte[] au, long pts, boolean mapped) {
            if (number <= received) return true;
            if (!sink.offer(au, pts, mapped)) return false;
            gaps += number - received - 1;
            received = number;
            return true;
        }

        synchronized boolean accept(byte[] plain) {
            ByteBuffer b = ByteBuffer.wrap(plain);
            if (b.remaining() < 4) return true;
            int number = b.getInt();
            if (number < -1) { feedback(number); return true; }
            if (number <= received || b.remaining() <= UNIT_HEADER) return true;
            long pts = b.getLong();
            boolean mapped = b.get() != 0;
            int length = b.getShort() & 65535;
            if (length == 0 || length > b.remaining()) return true;
            byte[] au = new byte[length];
            b.get(au);
            if (number > received + 1 && b.remaining() > UNIT_HEADER) {
                long oldPts = b.getLong();
                boolean oldMapped = b.get() != 0;
                int n = b.getShort() & 65535;
                if (n == b.remaining()) {
                    byte[] previous = new byte[n];
                    b.get(previous);
                    if (!tcp(number - 1, previous, oldPts, oldMapped)) return false;
                    recovered++;
                }
            }
            if (!tcp(number, au, pts, mapped)) return false;
            if (++count % 4 == 0) feedback(number);
            return true;
        }

        @Override public void run() {
            try {
                feedback(-1);
                byte[] data = new byte[MTU];
                DatagramPacket p = new DatagramPacket(data, data.length);
                while (!closed) {
                    p.setLength(data.length);
                    udp.receive(p);
                    if (!peer.equals(p.getAddress())) continue;
                    byte[] plain = wire.open(data, p.getLength(), 0, 0);
                    if (plain != null && !accept(plain)) break;
                }
            } catch (IOException | RuntimeException unavailable) {
                // Missing feedback sends the next blocks back over control TCP.
            } finally { close(); }
        }
    }

    private AudioLane() {}
}
