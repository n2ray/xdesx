// SPDX-License-Identifier: GPL-3.0-only
// Derived from Moonlight Host Android, MoonlightSession.sendFrame (see NOTICE.md).
// Xdesx supplies sealed access units, exact PTS, a per-path cookie and a connected socket.
package io.github.rasulnurmamedow.moonlighthost;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

public final class MoonlightSender {
    public interface Target { void send(byte[] data, int length) throws IOException; }
    private final Target target;
    private final byte[] packet = new byte[1200];
    private byte[] shardBuf = new byte[0];
    private int lowSeq;

    public MoonlightSender(long a, long b, Target target) {
        this.target = target;
        ByteBuffer.wrap(packet).putLong(a).putLong(b);
    }

    public void send(ByteBuffer sealed, long ptsUs, boolean keyFrame, int frame) throws IOException {
        ByteBuffer data = sealed.duplicate();
        int len = data.remaining();
        if (len <= 0 || len > Moonlight.MAX_FRAME) throw new IOException("invalid Moonlight video length");
        int payloadBlock = 1152;      // video bytes per packet
        int blockSize = 1184;         // whole UDP payload
        int frameLen = 16 + len;         // short frame header + exact PTS + sealed AU
        int totalPackets = (frameLen + payloadBlock - 1) / payloadBlock;

        int lastPayloadLen = frameLen % payloadBlock;
        if (lastPayloadLen == 0) lastPayloadLen = payloadBlock;

        // FEC blocks (Sunshine stream.cpp): data + parity <= 255 shards, at most 4 blocks.
        int pct = 20;
        int maxData = 255 * 100 / (100 + pct);
        int blocks = (totalPackets + maxData - 1) / maxData;
        if (blocks > 4) {
            pct = 0; // enormous frame: send without parity like Sunshine
            blocks = (totalPackets + 254) / 255;
            if (blocks > 4) {
                throw new IOException("Moonlight frame too large");
            }
        }
        int perBlock = (totalPackets + blocks - 1) / blocks;

        byte[] frameHeader = ByteBuffer.allocate(16).putLong(8, ptsUs).array();
        frameHeader[0] = 0x01;                       // short header
        frameHeader[3] = (byte) (keyFrame ? 2 : 1);  // frame type
        frameHeader[4] = (byte) lastPayloadLen;
        frameHeader[5] = (byte) (lastPayloadLen >> 8);

        long rtpTs = (ptsUs * 9 / 100) & 0xFFFFFFFFL;
        int curFrame = frame;

        for (int block = 0; block < blocks; block++) {
            int first = block * perBlock;
            int count = Math.min(perBlock, totalPackets - first);
            if (count <= 0) break;
            int parity = 0, blockPct = 0;
            if (pct > 0) {
                parity = (count * pct + 99) / 100;
                blockPct = pct;
                if (count + parity > 255) parity = 255 - count;
            }
            int shards = count + parity;
            if (shardBuf.length < shards * blockSize) shardBuf = new byte[shards * blockSize];
            java.util.Arrays.fill(shardBuf, 0, shards * blockSize, (byte) 0);
            ByteBuffer bb = ByteBuffer.wrap(shardBuf);

            // 1) Data shards: NV header (without RTP/fecInfo) + payload, as Sunshine
            //    has them when it computes parity.
            bb.order(ByteOrder.LITTLE_ENDIAN);
            for (int x = 0; x < count; x++) {
                int o = x * blockSize;
                bb.putInt(o + 16, ((lowSeq + x) & 0xFFFFFF) << 8);
                bb.putInt(o + 20, curFrame);
                int flags = 0x1;                   // FLAG_CONTAINS_PIC_DATA
                if (x == 0) flags |= 0x4;          // SOF of this FEC block
                if (x == count - 1) flags |= 0x2;  // EOF of this FEC block
                shardBuf[o + 24] = (byte) flags;
                shardBuf[o + 26] = 0x10;                                          // multiFecFlags
                shardBuf[o + 27] = (byte) ((block << 4) | ((blocks - 1) << 6));   // multiFecBlocks
                int at = o + 32, room = payloadBlock;
                if (block == 0 && x == 0) {
                    System.arraycopy(frameHeader, 0, shardBuf, at, frameHeader.length);
                    room -= frameHeader.length;
                    at += frameHeader.length;
                }
                data.get(shardBuf, at, Math.min(data.remaining(), room));
            }
            // 2) Parity shards over the whole packets (Reed-Solomon, nanors).
            if (parity > 0 && !VideoFec.encode(shardBuf, count, parity, blockSize)) {
                throw new IOException("Moonlight FEC encode failed");
            }
            // 3) Fields filled after FEC (the client fixes these up on recovered packets).
            for (int x = 0; x < shards; x++) {
                int o = x * blockSize;
                bb.order(ByteOrder.BIG_ENDIAN);
                shardBuf[o] = (byte) (0x80 | 0x10);
                shardBuf[o + 1] = 0;
                bb.putShort(o + 2, (short) ((lowSeq + x) & 0xFFFF));
                bb.putInt(o + 4, (int) rtpTs);
                bb.putInt(o + 8, 0);
                bb.order(ByteOrder.LITTLE_ENDIAN);
                bb.putInt(o + 20, curFrame);
                shardBuf[o + 27] = (byte) ((block << 4) | ((blocks - 1) << 6));
                bb.putInt(o + 28, (x << 12) | (count << 22) | (blockPct << 4));
                System.arraycopy(shardBuf, o, packet, 16, blockSize);
                target.send(packet, packet.length);
            }
            lowSeq += shards;
        }
    }
}
