// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.security.GeneralSecurityException;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * The session keys of one direction of an Apple media stream, derived from the master key material the media
 * configuration carries: RFC 3711 section 4.3.1, with the 256-bit encryption key of RFC 6188 section 3.1.
 *
 * <p>The material is 46 octets, a 32-octet master key and a 14-octet master salt. Each session key is the AES-CM
 * keystream of the master key whose counter starts at the master salt, with the key label in octet 7 (right-aligned
 * to the salt, next to the six octets of "index DIV key_derivation_rate" that are zero here) and two zero octets on
 * the right for the multiply-by-2^16. Labels 0/1/2 are the SRTP encryption key, authentication key and salt; 3/4/5
 * the same for SRTCP (section 4.3.2). The derivation rate is zero, so a packet index never enters it.
 */
final class SrtpKeys {
    /** n_e = 32 octets, the default 128 bits of the RFC raised by RFC 6188. */
    final SecretKeySpec encryption;
    /** n_a = 20 octets. */
    final SecretKeySpec authentication;
    /** n_s = 14 octets: the top of the 128-bit counter, left of its 16-bit packet counter. */
    final byte[] salt;

    /** The keys of the direction whose labels start at {@code first}: 0 for SRTP, 3 for SRTCP. */
    SrtpKeys(byte[] material, int first) throws GeneralSecurityException {
        if (material.length != 46) throw new IllegalArgumentException("expected 32+14 key octets");
        SecretKeySpec master = new SecretKeySpec(material, 0, 32, "AES");
        byte[] masterSalt = Arrays.copyOfRange(material, 32, 46);
        encryption = new SecretKeySpec(prf(master, masterSalt, first, 32), "AES");
        authentication = new SecretKeySpec(prf(master, masterSalt, first + 1, 20), "HmacSHA1");
        salt = prf(master, masterSalt, first + 2, 14);
    }

    /**
     * E(k_master, x * 2^16) truncated to {@code length}, where x is the master salt with the label exclusive-ored
     * into it: the AES-CM PRF that turns a master key and salt into session key material.
     */
    static byte[] prf(SecretKeySpec master, byte[] masterSalt, int label, int length)
            throws GeneralSecurityException {
        byte[] counter = new byte[16];
        System.arraycopy(masterSalt, 0, counter, 0, masterSalt.length);
        counter[7] ^= (byte) label;
        Cipher aes = Cipher.getInstance("AES/CTR/NoPadding");
        aes.init(Cipher.ENCRYPT_MODE, master, new IvParameterSpec(counter));
        return aes.doFinal(new byte[length]);
    }
}
