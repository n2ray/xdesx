package com.termux.x11;

import android.content.Context;
import android.os.Build;
import io.github.muntashirakon.adb.AdbConnection;
import io.github.muntashirakon.adb.AdbPairingRequiredException;
import io.github.muntashirakon.adb.AdbStream;
import io.github.muntashirakon.adb.AdbTlsProbe;
import io.github.muntashirakon.adb.PairingConnectionCtx;
import io.github.muntashirakon.adb.android.AdbMdns;
import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.PrivateKey;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.security.spec.PKCS8EncodedKeySpec;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * xdesx's identity towards adbd. Paired once, this key can open a shell whenever wireless debugging is on, so it stays in
 * the app's private no-backup directory. Revoking it is "revoke authorizations" in the developer options.
 */
final class ShellAdb {
    private AdbConnection connection;
    /** What shows in the list of paired devices. */
    private static final String DEVICE_NAME = "xdesx";
    private static final String KEY_FILE = "adb_key", CERT_FILE = "adb_cert";
    private static final int KEY_BITS = 2048;
    private static final long TIMEOUT_MS = 5000;
    /** The protocol version libadb speaks follows this. */
    static final int API = Build.VERSION.SDK_INT;

    private final PrivateKey privateKey;
    private final Certificate certificate;

    /**
     * True when xdesx has a key: made when it first tried to pair, so it says a pairing was attempted, not that adbd
     * accepted it. That, and nothing else, decides whether a start is worth trying — an update, a reboot or an adbd that
     * restarted says nothing about the key.
     */
    static boolean hasKey(Context context) {
        File dir = context.getNoBackupFilesDir();
        return new File(dir, KEY_FILE).exists() && new File(dir, CERT_FILE).exists();
    }

    ShellAdb(Context context) throws GeneralSecurityException, IOException {
        File keyFile = new File(context.getNoBackupFilesDir(), KEY_FILE), certFile = new File(context.getNoBackupFilesDir(), CERT_FILE);
        if (!keyFile.exists() || !certFile.exists()) {
            KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA");
            generator.initialize(KEY_BITS);
            KeyPair keys = generator.generateKeyPair();
            write(certFile, AdbCertificate.selfSigned(keys));
            write(keyFile, keys.getPrivate().getEncoded());
        }
        privateKey = KeyFactory.getInstance("RSA").generatePrivate(new PKCS8EncodedKeySpec(Files.readAllBytes(keyFile.toPath())));
        certificate = CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(Files.readAllBytes(certFile.toPath())));
    }

    private static void write(File file, byte[] data) throws IOException {
        try (FileOutputStream out = new FileOutputStream(file)) {
            out.write(data);
        }
    }

    synchronized boolean connect(int port, AdbTlsProbe.Peer peer)
            throws IOException, InterruptedException, AdbPairingRequiredException {
        disconnect();
        connection = new AdbConnection(port, privateKey, certificate, API, peer.key);
        return connection.connect(TIMEOUT_MS, TimeUnit.MILLISECONDS);
    }

    synchronized AdbStream openStream(String destination) throws IOException, InterruptedException {
        if (connection == null) throw new IOException("No local debugging connection");
        try {
            return connection.open(destination);
        } catch (AdbPairingRequiredException failed) {
            throw new IOException(failed);
        }
    }

    synchronized void disconnect() throws IOException {
        AdbConnection active = connection;
        connection = null;
        if (active != null) active.close();
    }

    synchronized void pair(String host, int port, String code) throws IOException, GeneralSecurityException {
        try (PairingConnectionCtx pairing = new PairingConnectionCtx(host, port,
                code.getBytes(java.nio.charset.StandardCharsets.UTF_8), privateKey, certificate, DEVICE_NAME)) {
            pairing.start();
        }
    }

    /**
     * Looks up one of adbd's services on this device. AdbMdns only accepts a result with this device's address and a port
     * that really is in use.
     *
     * @return the port, or 0 when not found in time
     */
    static int findPort(Context context, String serviceType, long timeoutMs) throws InterruptedException {
        final AtomicInteger found = new AtomicInteger();
        final CountDownLatch latch = new CountDownLatch(1);
        AdbMdns mdns = new AdbMdns(context, serviceType, (host, port) -> {
            if (port > 0) {
                found.set(port);
                latch.countDown();
            }
        });
        mdns.start();
        try {
            latch.await(timeoutMs, TimeUnit.MILLISECONDS);
        } finally {
            mdns.stop();
        }
        return found.get();
    }
}
