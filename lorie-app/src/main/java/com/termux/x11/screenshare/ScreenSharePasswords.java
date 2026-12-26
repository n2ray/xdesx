// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.app.KeyguardManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.hardware.biometrics.BiometricManager;
import android.hardware.biometrics.BiometricPrompt;
import android.os.CancellationSignal;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyInfo;
import android.security.keystore.KeyPermanentlyInvalidatedException;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import android.util.Log;

import com.termux.x11.app.R;

import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.util.Arrays;
import java.util.concurrent.Executor;

import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.GCMParameterSpec;

/**
 * A Mac password kept only if the user asked for it, and only encrypted: an AES-GCM key per Mac made in the
 * Android Keystore (in the phone's secure hardware, never readable by the app), usable for one operation after the
 * user proves it is them with a strong biometric, or with the phone's own lock-screen credential where none is
 * enrolled. A new fingerprint or face enrolled, or the lock screen removed, makes the key unusable: the saved
 * password is then forgotten. What the app stores is the ciphertext and its IV.
 */
public final class ScreenSharePasswords {
    private static final String TAG = ScreenShareSession.TAG, PREFS = "screenshare_secrets", KEYSTORE = "AndroidKeyStore";

    public interface Result {
        /** The password (the caller clears it), or null with a reason (cancelled, failed, key gone). */
        void done(char[] password, String error);
    }

    private ScreenSharePasswords() { }

    private static String alias(String hostId) {
        return "xdesk-screenshare-" + hostId;
    }

    private static SharedPreferences prefs(Context c) {
        return c.getApplicationContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    /** Saving is offered only with a secure lock screen (else nothing could protect the key). */
    public static boolean canSave(Context c) {
        KeyguardManager k = c.getSystemService(KeyguardManager.class);
        if (k == null || !k.isDeviceSecure()) return false;
        BiometricManager b = c.getSystemService(BiometricManager.class);
        return b == null || b.canAuthenticate(BiometricManager.Authenticators.BIOMETRIC_STRONG
            | BiometricManager.Authenticators.DEVICE_CREDENTIAL) == BiometricManager.BIOMETRIC_SUCCESS;
    }

    /** Hosts that refused a login since the app started: ask there, or a wrong kept password is tried for ever. */
    private static final java.util.Set<String> refused = java.util.concurrent.ConcurrentHashMap.newKeySet();

    public static void refused(String hostId) { refused.add(hostId); }

    public static boolean has(Context c, String hostId) {
        return !refused.contains(hostId) && prefs(c).contains(hostId + ".data");
    }

    public static void forget(Context c, String hostId) {
        refused.remove(hostId);
        prefs(c).edit().remove(hostId + ".data").remove(hostId + ".iv").apply();
        try {
            KeyStore ks = KeyStore.getInstance(KEYSTORE);
            ks.load(null);
            ks.deleteEntry(alias(hostId));
        } catch (Exception e) {
            Log.w(TAG, "forget key", e);
        }
    }

    /**
     * One or the other, never both: Android ties a key that takes both to the lock screen's identity, and refuses it
     * after a good fingerprint where the fingerprints were enrolled under an earlier one (seen on HyperOS).
     */
    private static SecretKey newKey(Context c, String hostId) throws Exception {
        BiometricManager b = c.getSystemService(BiometricManager.class);
        boolean biometric = b != null && b.canAuthenticate(BiometricManager.Authenticators.BIOMETRIC_STRONG)
            == BiometricManager.BIOMETRIC_SUCCESS;
        KeyGenerator g = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, KEYSTORE);
        g.init(new KeyGenParameterSpec.Builder(alias(hostId), KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256)
            .setUserAuthenticationRequired(true)
            .setUserAuthenticationParameters(0, biometric ? KeyProperties.AUTH_BIOMETRIC_STRONG : KeyProperties.AUTH_DEVICE_CREDENTIAL)
            .setInvalidatedByBiometricEnrollment(true)
            .build());
        return g.generateKey();
    }

    private static SecretKey key(String hostId) throws Exception {
        KeyStore ks = KeyStore.getInstance(KEYSTORE);
        ks.load(null);
        return (SecretKey) ks.getKey(alias(hostId), null);
    }

    /** What unlocks this key, as BiometricPrompt wants it. Keys made before 1.3.0 take both. */
    private static int authenticators(SecretKey key) throws Exception {
        int type = ((KeyInfo) SecretKeyFactory.getInstance(key.getAlgorithm(), KEYSTORE).getKeySpec(key, KeyInfo.class))
            .getUserAuthenticationType();
        return ((type & KeyProperties.AUTH_BIOMETRIC_STRONG) != 0 ? BiometricManager.Authenticators.BIOMETRIC_STRONG : 0)
            | ((type & KeyProperties.AUTH_DEVICE_CREDENTIAL) != 0 ? BiometricManager.Authenticators.DEVICE_CREDENTIAL : 0);
    }

    /** Asks for the user's fingerprint or lock screen, then encrypts and stores the password (a copy of it). */
    public static void save(Context activity, String hostId, String title, char[] password, Result result) {
        save(activity, hostId, new CancellationSignal(), title, password, result);
    }

    public static void save(Context activity, String hostId, CancellationSignal signal, String title, char[] password, Result result) {
        final char[] copy = Arrays.copyOf(password, password.length);
        try {
            forget(activity, hostId);
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            SecretKey k = newKey(activity, hostId);
            cipher.init(Cipher.ENCRYPT_MODE, k);
            prompt(activity, title, authenticators(k), cipher, signal, result, c -> {
                byte[] plain = bytes(copy);
                Arrays.fill(copy, (char) 0);
                try {
                    byte[] data = c.doFinal(plain);
                    prefs(activity).edit().putString(hostId + ".data", Base64.encodeToString(data, Base64.NO_WRAP))
                        .putString(hostId + ".iv", Base64.encodeToString(c.getIV(), Base64.NO_WRAP)).apply();
                    result.done(null, null);
                } finally {
                    Arrays.fill(plain, (byte) 0);
                }
            }, () -> Arrays.fill(copy, (char) 0));
        } catch (Exception e) {
            Arrays.fill(copy, (char) 0);
            Log.w(TAG, "save password", e);
            result.done(null, e.toString());
        }
    }

    /** Asks for the user's fingerprint or lock screen, then hands the saved password over. */
    public static void load(Context activity, String hostId, String title, Result result) {
        load(activity, hostId, new CancellationSignal(), title, result);
    }

    public static void load(Context activity, String hostId, CancellationSignal signal, String title, Result result) {
        SharedPreferences p = prefs(activity);
        String data = p.getString(hostId + ".data", null), iv = p.getString(hostId + ".iv", null);
        if (data == null || iv == null) {
            result.done(null, "none");
            return;
        }
        try {
            SecretKey k = key(hostId);
            if (k == null) throw new KeyPermanentlyInvalidatedException();
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.DECRYPT_MODE, k, new GCMParameterSpec(128, Base64.decode(iv, Base64.NO_WRAP)));
            prompt(activity, title, authenticators(k), cipher, signal, result, c -> {
                byte[] plain = c.doFinal(Base64.decode(data, Base64.NO_WRAP));
                try {
                    result.done(chars(plain), null);
                } finally {
                    Arrays.fill(plain, (byte) 0);
                }
            }, null);
        } catch (KeyPermanentlyInvalidatedException e) {
            // A new fingerprint, or the lock screen changed: the key is gone, and with it the password
            forget(activity, hostId);
            result.done(null, "invalidated");
        } catch (Exception e) {
            Log.w(TAG, "load password", e);
            result.done(null, e.toString());
        }
    }

    private interface Use { void run(Cipher c) throws Exception; }

    private static void prompt(Context activity, String title, int authenticators, Cipher cipher, CancellationSignal signal, Result result, Use use, Runnable cancelled) {
        Executor main = activity.getMainExecutor();
        BiometricPrompt.Builder bp = new BiometricPrompt.Builder(activity)
            .setTitle(title)
            .setAllowedAuthenticators(authenticators);
        // Without the lock screen as a way in, Android wants a button of ours
        if ((authenticators & BiometricManager.Authenticators.DEVICE_CREDENTIAL) == 0)
            bp.setNegativeButton(activity.getString(R.string.xd_cancel), main, (dialog, which) -> {
                if (cancelled != null) cancelled.run();
                result.done(null, "cancelled");
            });
        bp.build().authenticate(new BiometricPrompt.CryptoObject(cipher), signal, main,
            new BiometricPrompt.AuthenticationCallback() {
                @Override public void onAuthenticationSucceeded(BiometricPrompt.AuthenticationResult r) {
                    if (signal.isCanceled()) {
                        if (cancelled!=null) cancelled.run();
                        return;
                    }
                    try {
                        use.run(r.getCryptoObject().getCipher());
                    } catch (Exception e) {
                        Log.w(TAG, "password", e);
                        result.done(null, e.toString());
                    }
                }
                @Override public void onAuthenticationError(int code, CharSequence msg) {
                    if (cancelled != null) cancelled.run();
                    result.done(null, msg != null ? msg.toString() : "cancelled");
                }
            });
    }

    private static byte[] bytes(char[] c) {
        ByteBuffer b = StandardCharsets.UTF_8.encode(CharBuffer.wrap(c));
        byte[] out = Arrays.copyOfRange(b.array(), b.position(), b.limit());
        Arrays.fill(b.array(), (byte) 0);
        return out;
    }

    private static char[] chars(byte[] b) {
        CharBuffer c = StandardCharsets.UTF_8.decode(ByteBuffer.wrap(b));
        char[] out = Arrays.copyOfRange(c.array(), c.position(), c.limit());
        Arrays.fill(c.array(), (char) 0);
        return out;
    }
}
