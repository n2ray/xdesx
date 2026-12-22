// SPDX-License-Identifier: GPL-3.0-or-later OR Apache-2.0

// Adapted from libadb-android 3.1.1 for the xdesx loopback client. See LICENSES/libadb/README.md.
package io.github.muntashirakon.adb;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.VisibleForTesting;

import org.bouncycastle.util.encoders.Base64;

import java.math.BigInteger;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

import java.security.InvalidKeyException;

import java.security.interfaces.RSAPublicKey;

import java.util.Objects;

final class AndroidPubkey {
    /**
     * Size of an RSA modulus such as an encrypted block or a signature.
     */
    public static final int ANDROID_PUBKEY_MODULUS_SIZE = 2048 / 8;

    /**
     * Size of an encoded RSA key.
     */
    public static final int ANDROID_PUBKEY_ENCODED_SIZE = 3 * 4 + 2 * ANDROID_PUBKEY_MODULUS_SIZE;

    /**
     * Size of the RSA modulus in words.
     */
    public static final int ANDROID_PUBKEY_MODULUS_SIZE_WORDS = ANDROID_PUBKEY_MODULUS_SIZE / 4;

    /**
     * Converts a standard RSAPublicKey object to the special ADB format. Available since 4.2.2.
     *
     * @param publicKey RSAPublicKey object to convert
     * @param name      Name without null terminator
     * @return Byte array containing the converted RSAPublicKey object
     */
    @NonNull
    public static byte[] encodeWithName(@NonNull RSAPublicKey publicKey, @NonNull String name)
            throws InvalidKeyException {
        int pkeySize = 4 * (int) Math.ceil(ANDROID_PUBKEY_ENCODED_SIZE / 3.0);
        try (ByteArrayNoThrowOutputStream bos = new ByteArrayNoThrowOutputStream(pkeySize + name.length() + 2)) {
            bos.write(Base64.encode(encode(publicKey)));
            bos.write(getUserInfo(name));
            return bos.toByteArray();
        }
    }

    // Taken from get_user_info except that a custom name is used instead of host@user
    @VisibleForTesting
    @NonNull
    static byte[] getUserInfo(@NonNull String name) {
        return String.format(" %s\u0000", name).getBytes(java.nio.charset.StandardCharsets.UTF_8);
    }

    /**
     * Encodes the given key in the Android RSA public key binary format.
     *
     * @return Public RSA key in Android's custom binary format. The size of the key should be at least
     * {@link #ANDROID_PUBKEY_ENCODED_SIZE}
     */
    @NonNull
    public static byte[] encode(@NonNull RSAPublicKey publicKey) throws InvalidKeyException {
        BigInteger r32;
        BigInteger n0inv;
        BigInteger rr;

        if (publicKey.getModulus().toByteArray().length < ANDROID_PUBKEY_MODULUS_SIZE) {
            throw new InvalidKeyException("Invalid key length " + publicKey.getModulus().toByteArray().length);
        }

        ByteBuffer keyStruct = ByteBuffer.allocate(ANDROID_PUBKEY_ENCODED_SIZE).order(ByteOrder.LITTLE_ENDIAN);
        // Store the modulus size.
        keyStruct.putInt(ANDROID_PUBKEY_MODULUS_SIZE_WORDS); // modulus_size_words

        // Compute and store n0inv = -1 / N[0] mod 2^32.
        r32 = BigInteger.ZERO.setBit(32); // r32 = 2^32
        n0inv = publicKey.getModulus().mod(r32); // n0inv = N[0] mod 2^32
        n0inv = n0inv.modInverse(r32); // n0inv = 1/n0inv mod 2^32
        n0inv = r32.subtract(n0inv);  // n0inv = 2^32 - n0inv
        keyStruct.putInt(n0inv.intValue()); // n0inv

        // Store the modulus.
        keyStruct.put(Objects.requireNonNull(BigEndianToLittleEndianPadded(ANDROID_PUBKEY_MODULUS_SIZE, publicKey.getModulus())));

        // Compute and store rr = (2^(rsa_size)) ^ 2 mod N.
        rr = BigInteger.ZERO.setBit(ANDROID_PUBKEY_MODULUS_SIZE * 8); // rr = 2^(rsa_size)
        rr = rr.modPow(BigInteger.valueOf(2), publicKey.getModulus()); // rr = rr^2 mod N
        keyStruct.put(Objects.requireNonNull(BigEndianToLittleEndianPadded(ANDROID_PUBKEY_MODULUS_SIZE, rr)));

        // Store the exponent.
        keyStruct.putInt(publicKey.getPublicExponent().intValue()); // exponent

        return keyStruct.array();
    }

    @Nullable
    private static byte[] BigEndianToLittleEndianPadded(int len, @NonNull BigInteger in) {
        byte[] out = new byte[len];
        byte[] bytes = swapEndianness(in.toByteArray());  // Convert big endian -> little endian
        int num_bytes = bytes.length;
        if (len < num_bytes) {
            if (!fitsInBytes(bytes, num_bytes, len)) {
                return null;
            }
            num_bytes = len;
        }
        System.arraycopy(bytes, 0, out, 0, num_bytes);
        return out;
    }

    static boolean fitsInBytes(@NonNull byte[] bytes, int num_bytes, int len) {
        byte mask = 0;
        for (int i = len; i < num_bytes; i++) {
            mask |= bytes[i];
        }
        return mask == 0;
    }

    @NonNull
    private static byte[] swapEndianness(@NonNull byte[] bytes) {
        int len = bytes.length;
        byte[] out = new byte[len];
        for (int i = 0; i < len; ++i) {
            out[i] = bytes[len - i - 1];
        }
        return out;
    }
}
