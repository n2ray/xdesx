// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import io.github.n2ray.xdesk.receiver.Peer;
import io.github.n2ray.xdesx.video.VideoWire;
import io.github.rasulnurmamedow.moonlighthost.Moonlight;
import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.Random;
import static com.termux.x11.TransportCheck.check;

public final class MoonlightCheck {
    private static final long PTS = 123456789012L;
    private static final Random random = new Random(6);
    private static final String nonce = String.format("%064d", 3);
    private final TransportCheck path = new TransportCheck();
    private final Peer rx = new Peer();
    private final VideoWire seal = new VideoWire("pair", nonce, nonce);
    private final UdpSender tx = new UdpSender(path, 42, 0);

    MoonlightCheck() throws Exception {
        rx.wire = new VideoWire("pair", nonce, nonce);
        tx.probeMode();
        tx.enableMoonlight();
        rx.moonlight();
        byte[] ready = ByteBuffer.allocate(22).putInt(42).putShort((short)60002).putLong(11).putLong(22).array();
        check(tx.accept(ready,1) && tx.verify(tx.stop(),2));
        check(!tx.startOnKey(false,3) && tx.startOnKey(true,4));
    }

    private void picture(int size, boolean key) throws Exception {
        rx.expected = new byte[size];
        random.nextBytes(rx.expected);
        path.packets.clear();
        ByteBuffer data = seal.seal(ByteBuffer.wrap(rx.expected), PTS, key ? 2 : 0);
        tx.send(data, PTS, key, 10);
        check(data.position() == 0 && !path.packets.isEmpty());
    }

    private void test() throws Exception {
        try {
            // Multiple epochs, exact-boundary tails, four-block IDRs and RTP sequence wrap.
            for (int i=0; i<2500; i++) {
                if (i%100 == 0) {
                    boolean direct = (i/100)%2 == 1;
                    seal.format(VideoWire.AVC,1920,1080,i+1,direct);
                    rx.wire.format(VideoWire.AVC,1920,1080,i+1,direct);
                }
                int len = i%100 == 0 ? 825000 : i%100 == 1 ? 1112 : 25000;
                picture(len, i%100 == 0);
                if (i == 0) {
                    byte[] wrong = path.packets.get(0).clone();
                    wrong[1] ^= 1;
                    rx.receive(wrong);
                    byte[] malformed = path.packets.get(0).clone();
                    Arrays.fill(malformed,44,48,(byte)0);
                    rx.receive(malformed);
                }
                // Drop two data packets in one FEC group. Deliver the next pair out of order.
                if (len > 20000) {
                    path.packets.remove(0);
                    path.packets.remove(0);
                    java.util.Collections.swap(path.packets,0,1);
                }
                for (byte[] b : path.packets) rx.receive(b);
                check(rx.count == i+1);
            }
            check(rx.repaired() == 4950 && rx.lost() == 0 && rx.requests == 0);
            path.packets.clear();
            tx.idle(200);
            check(rx.idle(path.packets.get(0)) && !rx.idle(path.packets.get(0)));
            // Lose a picture beyond repair. Do not pass its dependent frame.
            picture(10000,false);
            picture(10000,false);
            for (byte[] b : path.packets) rx.receive(b);
            check(rx.count == 2500 && rx.requests > 0 && rx.lost() == 1);
            picture(10000,true);
            for (byte[] b : path.packets) rx.receive(b);
            check(rx.count == 2501);
            System.out.println("Moonlight RTP/RS: 2500 frames, 4950 repaired, epoch changes, idle, gap and IDR recovery OK");
        } finally { rx.close(); tx.close(); }
    }

    public static void main(String[] args) throws Exception {
        check(Moonlight.AVAILABLE);
        new MoonlightCheck().test();
        try (Moonlight.AudioEncoder enc = new Moonlight.AudioEncoder();
             Moonlight.AudioDecoder dec = new Moonlight.AudioDecoder()) {
            byte[] pcm = new byte[960], opus = new byte[256], out = new byte[960];
            random.nextBytes(pcm);
            for (int i=0;i<200;i++) {
                int n = enc.encode(pcm, opus);
                check(n == 80 && dec.decodeFrame(opus,n,out));
            }
            check(!Arrays.equals(out,new byte[960]) && !dec.decodeFrame(opus,999,out));
            System.out.println("Moonlight Opus: 200 x 5 ms stereo OK");
        }
    }
}
