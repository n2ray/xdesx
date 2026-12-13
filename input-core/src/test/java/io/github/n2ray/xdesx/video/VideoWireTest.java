package io.github.n2ray.xdesx.video;

import java.nio.ByteBuffer;
import java.util.Arrays;
import org.junit.Test;
import static org.junit.Assert.*;

public class VideoWireTest {
    private static VideoWire wire(char nonce) throws Exception {
        char[] phone = new char[64], receiver = new char[64];
        Arrays.fill(phone, 'a');
        Arrays.fill(receiver, nonce);
        return new VideoWire("unit-test", new String(phone), new String(receiver));
    }

    @Test public void sealedAccessUnitsSurviveTransportAndCodecChanges() throws Exception {
        VideoWire tx = wire('1'), rx = wire('1');
        for (int id=1; id<5; id++) {
            int codec = id == 2 ? VideoWire.HEVC : VideoWire.AVC;
            assertArrayEquals(tx.format(codec,1920,1080,id,id==2), rx.format(codec,1920,1080,id,id==2));
            for (int flag : new int[]{1,2,0}) {
                ByteBuffer b = ByteBuffer.allocateDirect(10001);
                b.position(1);
                byte[] packet = tx.seal(b, 23, flag).array();
                assertEquals(1, b.position());
                assertNull(rx.open(packet,packet.length,24,flag));
                assertNull(rx.open(packet,packet.length,23,flag^1));
                packet[12] ^= 1;
                assertNull(rx.open(packet,packet.length,23,flag));
                packet[12] ^= 1;
                assertArrayEquals(new byte[10000], rx.open(packet,packet.length,23,flag));
                assertNull(rx.open(packet,packet.length,23,flag));
            }
        }
    }

    @Test public void oldEpochAndWrongSessionCannotInject() throws Exception {
        VideoWire tx=wire('1'), rx=wire('1'), other=wire('2');
        tx.format(VideoWire.HEVC,1920,1080,1,true);
        rx.format(VideoWire.HEVC,1920,1080,2,true);
        other.format(VideoWire.HEVC,1920,1080,1,true);
        byte[] frame = tx.seal(ByteBuffer.wrap(new byte[12]), 123, 2).array();
        assertNull(rx.open(frame,frame.length,123,2));
        assertNull(other.open(frame,frame.length,123,2));
        assertNull(rx.open(frame,5,123,2));
    }
}
