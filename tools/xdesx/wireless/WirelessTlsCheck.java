package com.termux.x11;

import io.github.muntashirakon.adb.AdbConnection;
import io.github.muntashirakon.adb.AdbTlsProbe;
import io.github.muntashirakon.adb.AdbPairingRequiredException;
import java.io.*;
import java.net.*;
import java.nio.*;
import java.security.*;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.concurrent.*;
import javax.net.ssl.*;

/** Local synthetic peers only. No Android debugging service or saved credentials required. */
public final class WirelessTlsCheck {
    private static final int TIMEOUT = 5000;
    private static final int CNXN = 0x4e584e43, STLS = 0x534c5453, AUTH = 0x48545541;

    public static final class Identity {
        public final KeyPair keys;
        public final X509Certificate cert;
        public Identity() throws Exception {
            KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA");
            generator.initialize(2048);
            keys = generator.generateKeyPair();
            cert = (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(
                    new ByteArrayInputStream(AdbCertificate.selfSigned(keys)));
        }
        public SSLContext server(Identity client) throws Exception {
            KeyStore store = KeyStore.getInstance(KeyStore.getDefaultType());
            store.load(null);
            store.setKeyEntry("test", keys.getPrivate(), new char[0], new X509Certificate[]{cert});
            KeyManagerFactory keys = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm());
            keys.init(store, new char[0]);
            KeyStore pins = KeyStore.getInstance(KeyStore.getDefaultType());
            pins.load(null);
            pins.setCertificateEntry("test", client.cert);
            TrustManagerFactory trust = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
            trust.init(pins);
            SSLContext tls = SSLContext.getInstance("TLSv1.3");
            tls.init(keys.getKeyManagers(), trust.getTrustManagers(), null);
            return tls;
        }
    }

    private static void expect(Socket socket, int code) throws Exception {
        DataInputStream in = new DataInputStream(socket.getInputStream());
        byte[] bytes = new byte[24];
        in.readFully(bytes);
        ByteBuffer msg = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
        if (msg.getInt() != code) throw new AssertionError("Unexpected client message");
        in.readFully(new byte[msg.getInt(12)]);
    }

    private static void send(Socket socket, int code) throws Exception {
        socket.getOutputStream().write(ByteBuffer.allocate(24).order(ByteOrder.LITTLE_ENDIAN)
                .putInt(code).putInt(0x01000001).putInt(4096).putInt(0).putInt(0).putInt(~code).array());
    }

    private static FutureTask<Void> serve(ServerSocket server, SSLContext tls, int reply, boolean success) {
        FutureTask<Void> task = new FutureTask<>(() -> {
            try (Socket plain = server.accept()) {
                plain.setSoTimeout(TIMEOUT);
                plain.setTcpNoDelay(true);
                expect(plain, CNXN);
                send(plain, reply);
                if (reply != STLS) {
                    if (plain.getInputStream().read() != -1) throw new AssertionError("Answered cleartext peer");
                    return null;
                }
                expect(plain, STLS);
                try (SSLSocket s = (SSLSocket) tls.getSocketFactory().createSocket(plain, "localhost", server.getLocalPort(), true)) {
                    s.setUseClientMode(false);
                    s.setNeedClientAuth(true);
                    try {
                        s.startHandshake();
                    } catch (IOException aborted) {
                        if (success) throw aborted;
                        return null;
                    }
                    if (!success) throw new AssertionError("Unexpected client credentials");
                    send(s, CNXN);
                    expect(s, 0x4e45504f); // OPEN
                    ByteBuffer packets = ByteBuffer.allocate(51).order(ByteOrder.LITTLE_ENDIAN);
                    int okay = 0x59414b4f, write = 0x45545257;
                    packets.putInt(okay).putInt(2).putInt(1).putInt(0).putInt(0).putInt(~okay);
                    packets.putInt(write).putInt(2).putInt(1).putInt(3).putInt(0).putInt(~write);
                    packets.put(new byte[]{1, 2, 3});
                    s.getOutputStream().write(packets.array());
                    expect(s, okay);

                }
            }
            return null;
        });
        Thread thread = new Thread(task);
        thread.setDaemon(true);
        thread.start();
        return task;
    }

    private static void activationProblems() {
        // A missing announcement and an unrelated local listener are both common
        // on a local-only car network. Neither is evidence of a revoked pairing.
        for (String lastFailure : new String[]{null, "unrelated listener"}) {
            ActivationProblem missing = ActivationProblem.afterDiscovery(false, false, lastFailure, "no port");
            if (!missing.noPort || !"no port".equals(missing.message)) throw new AssertionError("Missing port");
        }
        // Don't replace a specific failure after discovery with advice to switch Wi-Fi.
        for (ActivationProblem problem : new ActivationProblem[]{
                ActivationProblem.afterDiscovery(true, false, "advertised", "no port"),
                ActivationProblem.afterDiscovery(false, true, "local TLS", "no port"),
                ActivationProblem.afterDiscovery(true, true, "refused", "no port"),
                new ActivationProblem("permission required")}) {
            if (problem.noPort || "no port".equals(problem.message)) throw new AssertionError(problem.message);
        }
    }

    public static void main(String[] args) throws Exception {
        activationProblems();
        Identity client = new Identity(), service = new Identity();
        SSLContext valid = service.server(client), changed = new Identity().server(client);
        try (ServerSocket server = new ServerSocket(0, 1, InetAddress.getByName("127.0.0.1"))) {
            server.setSoTimeout(TIMEOUT);
            int port = server.getLocalPort();
            FutureTask<Void> probe = serve(server, valid, STLS, false);
            AdbTlsProbe.Peer peer = AdbTlsProbe.probe(port, 37, TIMEOUT);
            probe.get(TIMEOUT, TimeUnit.MILLISECONDS);
            if (!peer.key.equals(service.keys.getPublic())) throw new AssertionError("Wrong probe key");
            // Same adbd identity, but the client is no longer authorized. Unlike a server
            // key change, this should reach the re-pair path, not a generic network failure.
            FutureTask<Void> revoked = serve(server, service.server(new Identity()), STLS, false);
            try (AdbConnection connection = new AdbConnection(port, client.keys.getPrivate(), client.cert, 37, peer.key)) {
                connection.connect(TIMEOUT, TimeUnit.MILLISECONDS);
                throw new AssertionError("Missing client certificate rejection");
            } catch (AdbPairingRequiredException expected) {
                revoked.get(TIMEOUT, TimeUnit.MILLISECONDS);
            }
            for (int reply : new int[]{AUTH, CNXN, STLS, STLS, STLS}) {
                boolean ok = reply == STLS && changed == null;
                FutureTask<Void> task = serve(server, ok ? valid : changed, reply, ok);
                boolean connected;
                try (AdbConnection connection = new AdbConnection(port, client.keys.getPrivate(), client.cert, 37, peer.key)) {
                    try {
                        connected = connection.connect(TIMEOUT, TimeUnit.MILLISECONDS);
                        if (connected) {
                            io.github.muntashirakon.adb.AdbStream stream = connection.open("test:");
                            // The server closes immediately after the ACK. Drain the packet after EOF.
                            task.get(TIMEOUT, TimeUnit.MILLISECONDS);
                            long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(TIMEOUT);
                            while (connection.isConnectionEstablished() && System.nanoTime() < deadline) Thread.sleep(1);
                            if (connection.isConnectionEstablished()) throw new AssertionError("Peer close not detected");
                            byte[] data = new byte[3];
                            if (stream.available() != 3 || stream.read(data, 0, 1) != 1 || stream.available() != 2
                                    || stream.read(data, 1, 2) != 2 || !java.util.Arrays.equals(data, new byte[]{1, 2, 3})
                                    || !stream.isClosed() || stream.available() != 0 || stream.read(data, 0, 1) != -1)
                                throw new AssertionError("final packet lost or missing EOF");
                        }
                    } catch (IOException rejected) {
                        if (ok) throw rejected;
                        connected = false;
                    }
                }
                task.get(TIMEOUT, TimeUnit.MILLISECONDS);
                if (ok != connected) throw new AssertionError("Unexpected connection state");
                if (reply == STLS) changed = null;
            }
        }
        System.out.println("PASS activation error classification, credential-free probe, reject AUTH, cleartext CNXN and changed key, revoked client, mutual TLS, partial reads after disconnect and EOF twice");
    }
}
