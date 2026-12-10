// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;
import java.security.GeneralSecurityException;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.IvParameterSpec;

/**
 * One inbound SRTP stream: RFC 3711 with the transforms Apple negotiates for every media stream, AES-256 counter
 * mode and HMAC-SHA1 with an 80-bit tag. The session keys come from {@link SrtpKeys}; this class holds only what one
 * stream tracks, its rollover counter and the stream it belongs to.
 *
 * <p>Nothing here touches the RTP header: the CSRC list and a header extension only move where the payload starts,
 * and stay part of the authenticated portion.
 */
final class SrtpStream {
    private static final int HEADER = 12;
    private static final int TAG = 10;
    private final SrtpKeys keys;
    private final Cipher ctr;
    private final Mac auth;
    /** The four octets of the rollover counter the tag covers (section 4.2). */
    private final byte[] roc = new byte[4];
    /** Reused: the 128-bit counter of one packet, rebuilt in place for each. */
    private final byte[] nonce = new byte[16];
    private final ByteBuffer counter = ByteBuffer.wrap(nonce);
    /** The newest index seen, or -1 before the first packet: the rollover counter of the next is estimated from it. */
    private long newest = -1;
    private int streamId;
    /** Packets that did not verify, or do not belong to this stream: never decrypted. */
    int rejected;

    SrtpStream(byte[] material) throws GeneralSecurityException {
        keys = new SrtpKeys(material, 0);
        ctr = Cipher.getInstance("AES/CTR/NoPadding");
        auth = Mac.getInstance("HmacSHA1");
        auth.init(keys.authentication);
    }

    static final class Payload {
        final long index;
        final byte[] data;
        Payload(long index, byte[] data) { this.index = index; this.data = data; }
    }

    /** The packet's payload decrypted and authenticated, or null: too short, another stream, a forged tag. */
    Payload open(byte[] packet, int length) throws GeneralSecurityException {
        if (length > packet.length || length <= HEADER + TAG || (packet[0] & 0xc0) != 0x80) return null;
        int start = payloadStart(packet, length - TAG);
        if (start < 0) return null;
        int id = u32(packet, 8);
        if (newest >= 0 && streamId != id) return null;
        long index = extend(u16(packet, 2));
        if (index < 0 || index >>> 48 != 0) return null;

        roc[0] = (byte)(index >>> 40); roc[1] = (byte)(index >>> 32);
        roc[2] = (byte)(index >>> 24); roc[3] = (byte)(index >>> 16);
        auth.update(packet, 0, length - TAG);
        if (!tagMatches(auth.doFinal(roc), packet, length - TAG)) {
            rejected++;
            return null;
        }

        // IV = (k_s * 2^16) XOR (SSRC * 2^64) XOR (i * 2^16), section 4.1.1: the salt keeps its place from octet 0,
        // the SSRC sits at octet 4 and the 48-bit index at octet 8, both exclusive-ored over the salt.
        for (int i = 0; i < 14; i++) nonce[i] = keys.salt[i];
        counter.putInt(4, counter.getInt(4) ^ id);
        counter.putLong(8, counter.getLong(8) ^ (index << 16));
        ctr.init(Cipher.DECRYPT_MODE, keys.encryption, new IvParameterSpec(nonce));
        byte[] data = ctr.doFinal(packet, start, length - TAG - start);
        if ((packet[0] & 32) != 0) {
            int padding = data[data.length - 1] & 255;
            if (padding == 0 || padding >= data.length) return null;
            data = Arrays.copyOf(data, data.length - padding);
        }
        newest = Math.max(newest, index);
        streamId = id;
        return new Payload(index, data);
    }

    /**
     * Where the payload starts: after the fixed header, the CSRC list, and the header extension when the X bit is
     * set (a 16-bit profile, a 16-bit length in 32-bit words, then that many words).
     */
    private static int payloadStart(byte[] packet, int end) {
        int start = HEADER + 4 * (packet[0] & 15);
        if ((packet[0] & 16) != 0) {
            if (start + 4 > end) return -1;
            start += 4 * (1 + u16(packet, start + 2));
        }
        return start < end ? start : -1;
    }

    /**
     * The 48-bit index of this sequence number (section 3.3.1): the newest index's rollover counter, corrected by
     * one when the 16-bit difference wraps, since 32768 is as far as either direction can reach.
     */
    private long extend(int sequence) {
        if (newest < 0) return sequence;
        long index = (newest & ~65535L) | sequence;
        if (newest - index > 32768) index += 65536;      // later, its sequence number wrapped past zero
        else if (index - newest > 32768) index -= 65536; // earlier, from before the last rollover
        return index;
    }

    /** Constant time, and no copy of either side: the tag's first ten octets against the packet's last ten. */
    private static boolean tagMatches(byte[] tag, byte[] packet, int at) {
        int difference = 0;
        for (int i = 0; i < TAG; i++) difference |= tag[i] ^ packet[at + i];
        return difference == 0;
    }

    private static int u16(byte[] b, int at) {
        return (b[at] & 255) << 8 | (b[at + 1] & 255);
    }

    private static int u32(byte[] b, int at) {
        return (b[at] & 255) << 24 | (b[at + 1] & 255) << 16 | (b[at + 2] & 255) << 8 | (b[at + 3] & 255);
    }
}
