// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * SrtpKeys and SrtpStream against the test vectors of RFC 3711: B.3 for the key derivation (with the 256-bit
 * encryption key of RFC 6188, which only lengthens the same keystream), B.2 for AES counter mode, and packets built
 * the way the RFC defines them, to cover the parts no appendix pins down: the rollover counter, a rotation of it,
 * a reordered packet, a forged tag, RTP padding, and the CSRC list and header extension Apple's sender puts in front
 * of the payload.
 */
public final class SrtpCheck {
    private static byte[] bytes(String hex) {
        String h = hex.replace(" ", "");
        byte[] out = new byte[h.length() / 2];
        for (int i = 0; i < out.length; i++) out[i] = (byte)Integer.parseInt(h.substring(2 * i, 2 * i + 2), 16);
        return out;
    }

    static void expect(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    static void expectEquals(byte[] got, byte[] want, String what) {
        if (!Arrays.equals(got, want)) {
            throw new AssertionError(what + ": got " + hex(got) + ", want " + hex(want));
        }
    }

    static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte v : b) s.append(String.format("%02X", v));
        return s.toString();
    }

    /** RFC 3711 B.3: master key and salt in, the three session keys out. Its master key is 128 bits; ours is 256. */
    static void derivation() throws Exception {
        byte[] masterKey = bytes("E1F97A0D3E018BE0D64FA32C06DE4139");
        byte[] masterSalt = bytes("0EC675AD498AFEEBB6960B3AABE6");
        SecretKeySpec master = new SecretKeySpec(masterKey, "AES");
        expectEquals(SrtpKeys.prf(master, masterSalt, 0, 16), bytes("C61E7A93744F39EE10734AFE3FF7A087"),
                "B.3 cipher key");
        expectEquals(SrtpKeys.prf(master, masterSalt, 2, 14), bytes("30CBBC08863D8C85D49DB34A9AE1"),
                "B.3 cipher salt");
        expectEquals(SrtpKeys.prf(master, masterSalt, 1, 20), bytes("CEBE321F6FF7716B6FD4AB49AF256A156D38BAA4"),
                "B.3 auth key, its first 20 octets");
        // The auth key is 94 octets there; its first two blocks are published, which is the keystream we take 20 of
        byte[] wide = SrtpKeys.prf(master, masterSalt, 1, 32);
        expectEquals(Arrays.copyOf(wide, 16), bytes("CEBE321F6FF7716B6FD4AB49AF256A15"),
                "B.3 auth key, its first block");
        expectEquals(Arrays.copyOfRange(wide, 16, 32), bytes("6D38BAA48F0A0ACF3C34E2359E6CDBCE"),
                "B.3 auth key, its second block");
        // The same derivation with a 256-bit master key (RFC 6188 3.1) is a keystream twice as long, not another
        // construction: SrtpKeys is that, and its three labels differ from SRTCP's (section 4.3.2)
        byte[] material = new byte[46];
        System.arraycopy(masterKey, 0, material, 0, 16);
        System.arraycopy(masterSalt, 0, material, 32, 14);
        SrtpKeys keys = new SrtpKeys(material, 0);
        SrtpKeys control = new SrtpKeys(material, 3);
        expect(keys.encryption.getEncoded().length == 32, "the encryption key is not 256 bits");
        expect(!Arrays.equals(control.encryption.getEncoded(), keys.encryption.getEncoded()),
                "the SRTCP encryption key is the SRTP one");
        expect(!Arrays.equals(control.salt, keys.salt), "the SRTCP salt is the SRTP one");
    }

    /** RFC 3711 B.2: AES counter mode with a given session key, salt, SSRC and index. */
    static void counterMode() throws Exception {
        byte[] key = bytes("2B7E151628AED2A6ABF7158809CF4F3C");
        byte[] salt = bytes("F0F1F2F3F4F5F6F7F8F9FAFBFCFD");
        byte[] iv = new byte[16];
        System.arraycopy(salt, 0, iv, 0, 14);
        Cipher ctr = Cipher.getInstance("AES/CTR/NoPadding");
        ctr.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(key, "AES"), new IvParameterSpec(iv));
        byte[] stream = ctr.doFinal(new byte[48]);
        expectEquals(Arrays.copyOf(stream, 16), bytes("E03EAD0935C95E80E166B16DD92B4EB4"), "B.2 block 0");
        expectEquals(Arrays.copyOfRange(stream, 16, 32), bytes("D23513162B02D0F72A43A2FE4A5F97AB"), "B.2 block 1");
        expectEquals(Arrays.copyOfRange(stream, 32, 48), bytes("41E95B3BB0A2E8DD477901E4FCA894C0"), "B.2 block 2");
    }

    /** One packet as RFC 3711 section 3.4 encrypts and authenticates it, ready for SrtpStream.open. */
    static byte[] protect(byte[] material, int ssrc, long index, byte[] payload, boolean pad) throws Exception {
        return protect(material, ssrc, index, payload, pad, 0, null);
    }

    /**
     * The same, with the CSRC list and the header extension Apple's sender puts in front of the payload: the tag
     * covers them too, and the payload starts after them.
     */
    static byte[] protect(byte[] material, int ssrc, long index, byte[] payload, boolean pad,
                          int csrcs, int[] extension) throws Exception {
        SrtpKeys keys = new SrtpKeys(material, 0);
        byte[] body = payload;
        if (pad) {
            body = Arrays.copyOf(payload, payload.length + 4);
            Arrays.fill(body, payload.length, body.length, (byte)4);  // four octets of padding, the last one counts
        }
        int header = 12 + 4 * csrcs + (extension == null ? 0 : 4 + 4 * extension.length);
        ByteBuffer packet = ByteBuffer.allocate(header + body.length + 10);
        packet.put((byte)(0x80 | csrcs | (extension != null ? 0x10 : 0) | (pad ? 0x20 : 0)));
        packet.put((byte)123);
        packet.putShort((short)(index & 0xffff));
        packet.putInt((int)(index >>> 16));            // the timestamp, unused here
        packet.putInt(ssrc);
        for (int i = 0; i < csrcs; i++) packet.putInt(0x40000000 | i);
        if (extension != null) {
            packet.putShort((short)0xbede).putShort((short)extension.length);
            for (int word : extension) packet.putInt(word);
        }
        ByteBuffer iv = ByteBuffer.allocate(16);
        System.arraycopy(keys.salt, 0, iv.array(), 0, 14);
        iv.putInt(4, iv.getInt(4) ^ ssrc);
        iv.putLong(8, iv.getLong(8) ^ (index << 16));
        Cipher ctr = Cipher.getInstance("AES/CTR/NoPadding");
        ctr.init(Cipher.ENCRYPT_MODE, keys.encryption, new IvParameterSpec(iv.array()));
        packet.put(ctr.doFinal(body));
        Mac mac = Mac.getInstance("HmacSHA1");
        mac.init(keys.authentication);
        mac.update(packet.array(), 0, header + body.length);
        packet.put(Arrays.copyOf(mac.doFinal(ByteBuffer.allocate(4).putInt((int)(index >>> 16)).array()), 10));
        return packet.array();
    }

    public static void main(String[] a) throws Exception {
        derivation();
        counterMode();

        byte[] material = new byte[46];
        for (int i = 0; i < 46; i++) material[i] = (byte)(i * 7 + 1);
        byte[] payload = new byte[1372];
        for (int i = 0; i < payload.length; i++) payload[i] = (byte)i;
        int ssrc = 0x1234abcd;

        SrtpStream stream = new SrtpStream(material);
        long[] sequence = {100, 101, 102};
        for (long index : sequence) {
            byte[] packet = protect(material, ssrc, index, payload, false);
            SrtpStream.Payload got = stream.open(packet, packet.length);
            expect(got != null && got.index == index, "index " + index + " did not open (" + got + ")");
            expectEquals(got.data, payload, "payload of index " + index);
        }
        // A forged tag: one octet of the payload changed under the tag, which must not reach the decoder
        byte[] forged = protect(material, ssrc, 103, payload, false);
        forged[20] ^= 1;
        int rejected = stream.rejected;
        expect(stream.open(forged, forged.length) == null, "a forged packet was decrypted");
        expect(stream.rejected == rejected + 1, "a forged packet was not counted");
        // ... and the stream carries on afterwards
        byte[] next = protect(material, ssrc, 103, payload, false);
        expect(stream.open(next, next.length) != null, "the stream stopped after a forged packet");

        // Padding comes off: the last octet says how many octets of it there are
        byte[] padded = protect(material, ssrc, 104, payload, true);
        SrtpStream.Payload withPad = stream.open(padded, padded.length);
        expect(withPad != null, "a padded packet did not open");
        expectEquals(withPad.data, payload, "payload after removing padding");

        // The CSRC list and the header extension an Apple sender puts in front of the payload: the tag covers them and
        // the counter decrypts from after them, so a payload that comes out shifted would show here
        byte[] headed = protect(material, ssrc, 105, payload, false, 2, new int[] {0xdeadbeef, 0xfeedface});
        SrtpStream.Payload behindHeader = stream.open(headed, headed.length);
        expect(behindHeader != null, "a packet with CSRCs and a header extension did not open");
        expectEquals(behindHeader.data, payload, "payload behind the CSRC list and the extension");

        // The rollover counter: the sequence number wraps at 65535 and the index keeps counting
        SrtpStream rolling = new SrtpStream(material);
        for (long index : new long[] {65534, 65535, 65536, 65537}) {
            byte[] packet = protect(material, ssrc, index, payload, false);
            SrtpStream.Payload got = rolling.open(packet, packet.length);
            expect(got != null && got.index == index, "index " + index + " around the rollover (" + got + ")");
        }
        // Reordered: an older packet keeps its own index instead of looking like a newer one
        byte[] older = protect(material, ssrc, 65530, payload, false);
        SrtpStream.Payload back = rolling.open(older, older.length);
        expect(back != null && back.index == 65530, "a reordered packet got index " + (back == null ? -1 : back.index));

        // Another stream's packets are not this stream's business
        byte[] other = protect(material, 0x22222222, 200, payload, false);
        expect(rolling.open(other, other.length) == null, "another SSRC's packet was accepted");

        // Short and truncated packets are refused without throwing
        expect(rolling.open(new byte[10], 10) == null, "a short packet was accepted");
        byte[] truncated = protect(material, ssrc, 300, payload, false);
        expect(rolling.open(truncated, truncated.length - 3) == null, "a truncated packet was accepted");
    }
}
