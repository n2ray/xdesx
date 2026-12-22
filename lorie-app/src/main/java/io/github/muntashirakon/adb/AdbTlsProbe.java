package io.github.muntashirakon.adb;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.PublicKey;
import java.security.cert.X509Certificate;

/**
 * Wireless debugging uses an ephemeral, self-signed adbd key. Probe without client credentials,
 * refuse legacy authentication, then bind the real connection to the key observed on this attempt.
 * The probe alone does not authenticate adbd. The shell still verifies its caller before use.
 */
public final class AdbTlsProbe {
    private AdbTlsProbe() {}

    public static final class Peer {
        public final PublicKey key;
        public final String identity;

        private Peer(X509Certificate certificate) throws GeneralSecurityException {
            key = certificate.getPublicKey();
            // Preserve the existing boot-scoped certificate history used for pairing-loss reporting.
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(certificate.getEncoded());
            StringBuilder hex = new StringBuilder(64);
            for (byte b : digest) hex.append(String.format("%02x", b));
            identity = hex.toString();
        }
    }

    public static Peer probe(int port, int api, int timeoutMs) throws IOException {
        String host = "127.0.0.1";
        try (Socket plain = new Socket()) {
            plain.connect(new InetSocketAddress(host, port), timeoutMs);
            plain.setSoTimeout(timeoutMs);
            plain.setTcpNoDelay(true);
            OutputStream out = plain.getOutputStream();
            InputStream in = plain.getInputStream();
            out.write(AdbProtocol.generateConnect(api));
            out.flush();
            AdbProtocol.Message reply = AdbProtocol.Message.parse(in, AdbProtocol.getProtocolVersion(api), AdbProtocol.getMaxData(api));
            if (reply.command == AdbProtocol.A_AUTH) throw new IOException("asks for an old style AUTH instead of TLS");
            if (reply.command != AdbProtocol.A_STLS) throw new IOException(String.format("answers 0x%x instead of STLS", reply.command));
            out.write(AdbProtocol.generateStls());
            out.flush();
            return new Peer(AdbTls.probe(plain));
        } catch (GeneralSecurityException e) {
            throw new IOException(e);
        }
    }
}
