package io.github.n2ray.xdesk.receiver;

import org.junit.Test;
import java.net.SocketTimeoutException;
import java.net.Socket;
import java.net.ServerSocket;
import java.net.InetAddress;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Random;
import static org.junit.Assert.*;

public class RtpVideoTest implements RtpVideo.Sink {
    private final RtpVideo video = new RtpVideo(11, 22, this);
    private final List<byte[]> output = new ArrayList<>();
    private int requests;
    private boolean reject, resetAllowed;
    private int resets;
    public boolean recoverDecoder() {
        resets++;
        return resetAllowed;
    }
    private static final int C = 1152;
    private static final byte[] SMALL = {1, 2, 3};

    public boolean frame(long pts, int flags, byte[] bytes, int size) {
        if (reject) return true;
        output.add(Arrays.copyOf(bytes, size));
        return false;
    }

    public void requestKey() { requests++; }

    private static ByteBuffer packet(int id, boolean key, byte[] data, int index, boolean fec) {
        int n = fec ? C : Math.min(C, data.length - C * index);
        ByteBuffer b = ByteBuffer.allocate(48 + n);
        b.put((byte) 0x80).put((byte) (fec ? 97 : 96)).putShort((short) index).putInt(id * 1500);
        b.putInt(11).putLong(11).putLong(22).putInt(id).putInt(data.length).putLong(id * 16667L);
        b.putShort((short) index).put((byte) (key ? 2 : 0)).put((byte) 0);
        if (fec) {
            for (int i = index*C; i < Math.min(data.length, (index+8)*C); i++)
                b.array()[48 + i%C] ^= data[i];
        } else b.put(data, index*C, n);
        b.rewind();
        return b;
    }

    private void send(int id, boolean key, byte[] data, int part) {
        video.packet(packet(id, key, data, part, false), 0);
    }

    @Test public void reorderBudgetShrinksAndRecoversAfterAGap() {
        for (int i=0; i<360; i++) send(i, i==0, SMALL, 0);
        assertEquals(8_000_000L, video.reorderNs());
        send(361, false, SMALL, 0);
        video.tick(7_999_999L);
        assertEquals(0, video.losses);
        video.tick(8_000_000L);
        assertEquals(1, video.losses);
        assertEquals(20_000_000L, video.reorderNs());
    }

    @Test public void partialPictureGetsFullBudgetEvenAfterCleanRun() {
        for (int i=0; i<360; i++) send(i, i==0, SMALL, 0);
        byte[] frame = new byte[3*C];
        send(360, false, frame, 0);
        video.packet(packet(360, false, frame, 1, false), 12_000_000L);
        video.packet(packet(360, false, frame, 0, true), 14_000_000L);
        assertEquals(361, video.delivered);
        assertEquals(1, video.recovered);
        assertEquals(0, video.losses);
    }

    @Test public void inOrderDoesNotWaitForParityOrTimer() {
        send(0, true, SMALL, 0);
        assertEquals(1, output.size());
        send(2, false, SMALL, 0);
        send(1, false, new byte[]{9}, 0);
        assertEquals(3, output.size());
        assertEquals(9, output.get(1)[0]);
        assertEquals(0, requests);
    }

    @Test public void losslessRepairAcrossGroupsIncludingShortTail() {
        byte[] frame = new byte[C * 10 + 17];
        new Random(9).nextBytes(frame);
        for (int id = 0; id < 24; id++) {
            video.packet(packet(id, true, frame, 8, true), 0);
            for (int i = 10; i >= 0; i--) {
                if (i == id%8 || i == 8 + id%3) continue;
                send(id, true, frame, i);
                send(id, true, frame, i);
            }
            video.packet(packet(id, true, frame, 0, true), 0);
            assertArrayEquals(frame, output.get(id));
        }
        assertEquals(48, video.recovered);
        assertEquals(0, requests);
    }

    @Test public void randomizedVariableSizeFramesSurviveOneLossPerGroup() {
        Random random = new Random(101);
        for (int id = 0; id < 300; id++) {
            byte[] data = new byte[id == 0 ? 2 << 20 : 1 + random.nextInt(64000)];
            random.nextBytes(data);
            int count = (data.length + C - 1) / C;
            List<ByteBuffer> packets = new ArrayList<>();
            for (int first = 0; first < count; first += 8) {
                int end = Math.min(count, first + 8);
                int lost = first + random.nextInt(end - first);
                packets.add(packet(id, id == 0, data, first, true));
                for (int i = first; i < end; i++)
                    if (i != lost) packets.add(packet(id, id == 0, data, i, false));
            }
            Collections.shuffle(packets, random);
            for (ByteBuffer b : packets) video.packet(b, id * 16_666_667L);
            assertArrayEquals(data, output.get(id));
        }
        assertEquals(0, requests);
    }

    @Test public void missingReferencesBlockDependentFramesUntilFreshKey() {
        send(0, true, SMALL, 0);
        send(1, false, new byte[3*C], 0);
        video.packet(packet(1, false, new byte[3*C], 0, true), 0);
        send(2, false, SMALL, 0);
        video.tick(19_999_999);
        assertEquals(0, requests);
        video.tick(20_000_000);
        assertTrue(requests > 0);
        send(3, false, SMALL, 0);
        assertEquals(1, output.size());
        send(4, true, SMALL, 0);
        assertEquals(2, output.size());
    }

    @Test public void badHeadersOversizeAndOldEpochAreIgnored() {
        for (int offset : new int[]{0, 1, 8, 12, 20, 32, 44, 46, 47}) {
            ByteBuffer p = packet(0, true, SMALL, 0, false);
            p.put(offset, (byte) 127);
            video.packet(p, 0);
        }
        for (int len = 0; len < 49; len++) video.packet(ByteBuffer.allocate(len), 0);
        video.packet(ByteBuffer.allocate(1201), 0);
        assertEquals(0, output.size());
        send(0, true, SMALL, 0);
        send(0, true, SMALL, 0);
        assertEquals(1, output.size());
    }

    @Test public void skipLargeGapAndHandleWrap() {
        send(Integer.MAX_VALUE, true, SMALL, 0);
        send(Integer.MIN_VALUE, false, SMALL, 0);
        send(-1, true, SMALL, 0);
        send(0, false, SMALL, 0);
        assertEquals(4, output.size());
    }

    @Test public void decoderBackpressureRequiresKey() {
        reject = true;
        send(0, true, SMALL, 0);
        reject = false;
        send(1, false, SMALL, 0);
        assertEquals(0, output.size());
        send(2, true, SMALL, 0);
        assertEquals(1, output.size());
    }

    @Test public void idleAndReplayTriggerFallbackAfterLastAcceptedFrame() throws Exception {
        long[] now = {0};
        byte[] data = packet(0, true, SMALL, 0, false).array();
        int reason = UdpVideo.read(p -> {
            now[0] += 10_000_000;
            assertTrue(now[0] <= 600_000_000);
            if (now[0] < 100_000_000) throw new SocketTimeoutException();
            assertEquals(1201, p.getLength());
            System.arraycopy(data, 0, p.getData(), 0, data.length);
            p.setLength(data.length);
        }, video, () -> now[0], null);
        assertEquals(1, output.size());
        assertEquals(600_000_000, now[0]);
        assertEquals(UdpVideo.SILENT, reason);
        assertTrue(requests > 0);
    }

    private int simulate(boolean incomplete, int recoverAt) throws Exception {
        long[] now = {0};
        return UdpVideo.read(p -> {
            now[0] += 10_000_000;
            int id = (int) (now[0] / 10_000_000) - 1;
            assertTrue(id < 310);
            if (id > recoverAt) throw new SocketTimeoutException();
            reject = id < recoverAt && !incomplete;
            byte[] data = packet(id, true, id < recoverAt && incomplete ? new byte[2*C] : SMALL, 0, false).array();
            System.arraycopy(data, 0, p.getData(), 0, data.length);
            p.setLength(data.length);
        }, video, () -> now[0], null);
    }

    @Test public void activeStreamSurvivesBriefDecoderStarvation() throws Exception {
        assertEquals(UdpVideo.SILENT, simulate(false, 80));
        assertEquals(80, video.rejected);
        assertEquals(1, video.delivered);
    }

    @Test public void persistentDecoderStarvationIsBounded() throws Exception {
        assertEquals(UdpVideo.DECODER, simulate(false, 200));
        assertEquals(150, video.rejected);
    }

    @Test public void lateKeyAfterLocalResetKeepsUdp() throws Exception {
        resetAllowed = true;
        assertEquals(UdpVideo.SILENT, simulate(false, 180));
        assertEquals(1, resets);
        assertEquals(1, video.delivered);
    }

    @Test public void localRecoveryCannotExtendStallForever() throws Exception {
        resetAllowed = true;
        assertEquals(UdpVideo.DECODER, simulate(false, 300));
        assertEquals(1, resets);
        assertEquals(250, video.rejected);
    }

    @Test public void partialFramesDoNotMaskLossForever() throws Exception {
        assertEquals(UdpVideo.INCOMPLETE, simulate(true, 200));
        assertTrue(video.losses > 0);
        assertEquals(0, resets);
    }

    private static ByteBuffer pulse(int next, int sequence) {
        ByteBuffer b = ByteBuffer.allocate(24).putLong(11).putLong(22).putInt(next).putInt(sequence);
        b.rewind();
        return b;
    }

    @Test public void idleNeedsCorrectOfferFreshPulseAndCompleteVideo() {
        send(0, true, SMALL, 0);
        assertFalse(video.idle(pulse(1, 1)));
        video.allowIdle();
        assertFalse(video.idle(pulse(1, 1).putLong(8, 23)));
        assertTrue(video.idle(pulse(1, 1)));
        assertFalse(video.idle(pulse(1, 1)));
        assertFalse(video.idle(pulse(2, 2)));
        send(1, false, new byte[2*C], 0);
        video.tick(21_000_000L);
        assertFalse(video.idle(pulse(2, 2)));
        send(2, true, SMALL, 0);
        assertTrue(video.idle(pulse(3, 3)));
    }

    @Test public void staticDesktopSurvivesThirtySecondsThenDetectsDeadLink() throws Exception {
        video.allowIdle();
        long[] now = {0};
        int reason = UdpVideo.read(p -> {
            now[0] += 10_000_000L;
            int tick = (int)(now[0] / 10_000_000L);
            assertTrue(tick <= 3100);
            byte[] data;
            if (tick == 1) data = packet(0, true, SMALL, 0, false).array();
            else if (tick % 10 == 0 && tick <= 3000) data = pulse(1, tick).array();
            else throw new SocketTimeoutException();
            System.arraycopy(data, 0, p.getData(), 0, data.length);
            p.setLength(data.length);
            if (tick <= 3000) assertEquals(0, requests);
        }, video, () -> now[0], null);
        assertEquals(31_000_000_000L, now[0]);
        assertEquals(UdpVideo.SILENT, reason);
        assertEquals(1, output.size());
    }

    @Test public void verifiedIdleSurvivesAHiccupButMotionRestoresShortDeadline() throws Exception {
        video.allowIdle();
        long[] now = {0};
        int reason = UdpVideo.read(p -> {
            now[0] += 10_000_000L;
            int tick = (int)(now[0] / 10_000_000L);
            assertTrue(tick <= 130);
            byte[] data;
            if (tick == 1) data = packet(0, true, SMALL, 0, false).array();
            else if (tick == 10) data = pulse(1, 1).array();
            else if (tick == 80) data = packet(1, false, SMALL, 0, false).array();
            else throw new SocketTimeoutException();
            System.arraycopy(data, 0, p.getData(), 0, data.length);
            p.setLength(data.length);
        }, video, () -> now[0], null);
        assertEquals(1_300_000_000L, now[0]);
        assertEquals(UdpVideo.SILENT, reason);
        assertEquals(2, output.size());
    }

    @Test public void audioBufferGrowsOnUnderrunsAndDecaysAfterEightQuietSeconds() {
        Audio.BufferPolicy policy = new Audio.BufferPolicy();
        assertEquals(32, policy.update(0, 0));
        assertEquals(40, policy.update(1, 1));
        assertEquals(40, policy.update(2, 1));
        assertEquals(48, policy.update(3, 5));
        assertEquals(56, policy.update(4, 6));
        assertEquals(56, policy.update(5, 8));
        assertEquals(56, policy.update(8_000_000_004L, 8));
        assertEquals(48, policy.update(8_000_000_005L, 8));
        assertEquals(40, policy.update(16_000_000_005L, 8));
        assertEquals(32, policy.update(24_000_000_005L, 8));
        assertEquals(32, policy.update(32_000_000_005L, 8));
    }

    @Test public void legacyTrackDetectsDryPlaybackAndBoundsBursts() {
        Audio.BurstGuard guard = new Audio.BurstGuard();
        int cap = Audio.budget(48000, 2048);
        assertEquals(0, guard.update(1, 0, 240, 48000, cap, true));
        assertEquals(0, guard.update(5_000_001, 0, 240, 48000, cap, true));
        assertEquals(8, guard.update(40_000_001, 0, 240, 48000, cap, true));
        assertEquals(1, guard.emptyEvents);
        assertEquals(50_000_001, guard.primeUntil);
        assertEquals(16, guard.update(41_000_001, cap + 300, 240, 48000, cap, true));
        for (int i = 0; i < 10; i++)
            assertEquals(24, guard.update(50_000_000 + i, cap + 2000, 240, 48000, cap, true));
        assertEquals(16, guard.update(31_000_000_000L, 300, 240, 48000, cap, true));
        assertEquals(8, guard.update(62_000_000_000L, 300, 240, 48000, cap, true));
        assertEquals(0, guard.update(93_000_000_000L, 300, 240, 48000, cap, true));
        assertEquals(0, guard.update(94_000_000_000L, 0, 240, 48000, cap, false));
        assertEquals(1, guard.emptyEvents);
    }

    @Test public void coarseLegacyPlayHeadCannotKeepReprimingOnEveryBlock() {
        Audio.BurstGuard guard = new Audio.BurstGuard();
        int cap = Audio.budget(48000, 2048);
        guard.update(1, 1200, 240, 48000, cap, true);
        for (int i = 1; i < 50; i++) guard.update(i * 5_000_000L, 0, 240, 48000, cap, true);
        assertEquals(1, guard.emptyEvents);
        assertEquals(15_000_000L, guard.primeUntil);
    }

    @Test public void audioHeadWrapAndBufferLimits() {
        assertEquals(2880, Audio.budget(48000, 960));
        assertEquals(2880, Audio.budget(48000, 1536));
        assertEquals(5760, Audio.budget(48000, 4800));
        assertEquals(1000L, Audio.advance(1000, 900, 2000));
        assertEquals(1100L, Audio.advance(1000, 1100, 2000));
        assertEquals(0x100000005L, Audio.advance(0xfffffffeL, 5, 0x100000010L));
    }

    @Test public void actualUdpPathMustBeProvenAndCommittedBeforeDecoding() throws Exception {
        InetAddress local = InetAddress.getLoopbackAddress();
        try (ServerSocket server = new ServerSocket(0, 1, local);
             Socket phone = new Socket(local, server.getLocalPort());
             Socket tcp = server.accept();
             DatagramSocket tx = new DatagramSocket(0, local)) {
            CountDownLatch ok = new CountDownLatch(1), stopped = new CountDownLatch(1);
            UdpVideo rx = new UdpVideo(tcp, tx.getLocalPort(), 11, 22, this, stopped::countDown, new UdpVideo.Feedback() {
                public void pathOk() { ok.countDown(); }
                public void report(int reason, int frames, int repaired, int gaps, int rejected, int skipped) {}
            });
            rx.start();
            try {
                byte[] cookie = ByteBuffer.allocate(16).putLong(11).putLong(23).array();
                tx.send(new DatagramPacket(cookie, 16, local, rx.port()));
                assertFalse(ok.await(40, TimeUnit.MILLISECONDS));
                assertFalse(rx.commit());
                cookie[15] = 22;
                tx.send(new DatagramPacket(cookie, 16, local, rx.port()));
                assertTrue(ok.await(1, TimeUnit.SECONDS));
                // A quiet Mac can answer a second FIR after the old one second receiver timeout.
                assertFalse(stopped.await(1150, TimeUnit.MILLISECONDS));
                byte[] frame = packet(0, true, SMALL, 0, false).array();
                tx.send(new DatagramPacket(frame, frame.length, local, rx.port()));
                assertTrue(rx.pending());
                assertTrue(output.isEmpty());
                assertTrue(rx.commit());
                assertFalse(rx.commit());
                assertTrue(stopped.await(2, TimeUnit.SECONDS));
                assertEquals(1, output.size());
            } finally {
                rx.finish();
            }
        }
    }
}
