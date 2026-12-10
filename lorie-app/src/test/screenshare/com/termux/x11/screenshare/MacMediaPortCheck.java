package com.termux.x11.screenshare;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.util.Arrays;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * MacMediaPort: Apple sends to fixed local ports and the sending Mac's address, not its UDP source port, picks the
 * session; one session per Mac per port; the socket lives until its last peer leaves, so a disconnect leaves no
 * listener and the next connect (a retry, a reconnect) meets no "already has an active sharing session".
 */
public final class MacMediaPortCheck {
    private static final int PORT = 45911;
    /** The Mac this phone talks to, and a second one at an address that is only ever a key in the table. */
    private static final InetAddress MAC, OTHER;

    static {
        try {
            MAC = InetAddress.getByName("127.0.0.1");
            OTHER = InetAddress.getByName("192.0.2.1");
        } catch (IOException e) {
            throw new ExceptionInInitializerError(e);
        }
    }

    static void expect(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    /** What this peer's session is handed from now on. */
    static ArrayBlockingQueue<byte[]> listen(MacMediaPort peer) {
        ArrayBlockingQueue<byte[]> queue = new ArrayBlockingQueue<>(4);
        peer.receiver = (b, length, time) -> queue.offer(Arrays.copyOf(b, length));
        return queue;
    }

    /** A socket that talks to the port as a Mac would, from the phone's own address. */
    static void send(byte[] data) throws IOException {
        try (DatagramSocket s = new DatagramSocket(0, InetAddress.getLoopbackAddress())) {
            s.send(new DatagramPacket(data, data.length, MAC, PORT));
        }
    }

    public static void main(String[] a) throws Exception {
        MacMediaPort first = MacMediaPort.open(PORT, MAC);
        // One session per Mac: a second entry on the same Mac, or the first one still half open, says so
        try {
            MacMediaPort.open(PORT, MAC);
            throw new AssertionError("a second session for the same Mac was allowed");
        } catch (IOException expected) {
            expect(expected.getMessage().contains("already has an active sharing session"), expected.getMessage());
        }
        // Another Mac on the same port is another session: this Mac's packets are not its business
        MacMediaPort other = MacMediaPort.open(PORT, OTHER);
        ArrayBlockingQueue<byte[]> mine = listen(first), theirs = listen(other);
        send(new byte[] {1, 2, 3});
        byte[] got = mine.poll(2000, TimeUnit.MILLISECONDS);
        expect(got != null && got.length == 3 && got[2] == 3, "the Mac's own packets do not arrive");
        expect(theirs.poll(100, TimeUnit.MILLISECONDS) == null, "another Mac was handed this Mac's packet");
        // The first Mac goes: the socket stays for the second one
        first.close();
        expect(!first.available(), "a closed session still has a route");
        try {
            first.send(new DatagramPacket(new byte[1], 1, MAC, PORT));
            throw new AssertionError("a closed session still sends");
        } catch (IOException expected) { }
        expect(other.available(), "the second Mac's route went with the first one");
        // ... and the port takes that Mac again at once: the retry after a network blip
        MacMediaPort again = MacMediaPort.open(PORT, MAC);
        expect(again.available(), "the port refused the same Mac again after its session closed");
        again.close();
        other.close();
        // Last peer gone: no listener left behind (the port can be bound by hand)
        // A socket closed while its reader blocks in receive() is released when that thread wakes (JDK 17's NIO
        // datagram socket), so the port comes free a moment later, not at once.
        for (int attempt = 0; ; attempt++) {
            try (DatagramSocket bound = new DatagramSocket(PORT)) {
                expect(bound.isBound(), "the port is not bound");
                break;
            } catch (IOException left) {
                if (attempt == 40) throw new AssertionError("a closed session left the port bound: " + left.getMessage());
                try { Thread.sleep(50); } catch (InterruptedException e) { throw new AssertionError(e); }
            }
        }
        // And a later session binds it normally
        MacMediaPort later = MacMediaPort.open(PORT, MAC);
        expect(later.available(), "the port could not be opened again");
        later.close();
    }
}
