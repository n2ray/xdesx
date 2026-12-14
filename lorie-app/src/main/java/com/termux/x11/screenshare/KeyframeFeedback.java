// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.net.*;
import java.nio.ByteBuffer;
import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.IvParameterSpec;

/** Reduced-size RTCP FIR, protected with the negotiated viewer-to-host SRTCP key. */
final class KeyframeFeedback implements AvcReceiver.Feedback {
    private final int sender;
    private final MacMediaPort socket;
    private final InetAddress host;
    private final SrtpKeys keys;
    private final Mac mac;
    private int index;

    KeyframeFeedback(byte[] seed, int sender, MacMediaPort socket, InetAddress host) throws Exception {
        this.sender = sender;
        this.socket = socket;
        this.host = host;
        keys = new SrtpKeys(seed, 3);       // this direction's SRTCP keys: labels 3, 4, 5
        mac = Mac.getInstance("HmacSHA1");
        mac.init(keys.authentication);
    }

    @Override public void request(int mediaSsrc) throws Exception {
        int id = ++index;
        // SRTCP's counter is (k_s * 2^16) XOR (SSRC * 2^64) XOR (index * 2^16), RFC 3711 sections 4.1.1 and 4.3.2
        ByteBuffer iv = ByteBuffer.allocate(16);
        iv.put(keys.salt).position(4);
        iv.putInt(iv.getInt(4) ^ sender).position(10);
        iv.putInt(iv.getInt(10) ^ id);
        Cipher cipher = Cipher.getInstance("AES/CTR/NoPadding");
        cipher.init(Cipher.ENCRYPT_MODE, keys.encryption, new IvParameterSpec(iv.array()));
        byte[] report = ByteBuffer.allocate(12).putInt(0).putInt(mediaSsrc).putInt(id << 24).array();
        ByteBuffer packet = ByteBuffer.allocate(34);
        packet.putShort((short)0x84ce).putShort((short)4).putInt(sender);
        packet.put(cipher.doFinal(report)).putInt(id | 0x80000000);
        mac.update(packet.array(), 0, packet.position());
        packet.put(mac.doFinal(), 0, 10);
        socket.send(new DatagramPacket(packet.array(), packet.capacity(), host, 5901));
    }
}
