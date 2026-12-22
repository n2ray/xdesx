package io.github.muntashirakon.adb;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.net.Socket;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.PublicKey;
import java.security.SecureRandom;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.Objects;

import org.bouncycastle.crypto.util.PrivateKeyFactory;
import org.bouncycastle.tls.AlertDescription;
import org.bouncycastle.tls.Certificate;
import org.bouncycastle.tls.CertificateEntry;
import org.bouncycastle.tls.CertificateRequest;
import org.bouncycastle.tls.DefaultTlsClient;
import org.bouncycastle.tls.ProtocolVersion;
import org.bouncycastle.tls.SignatureAndHashAlgorithm;
import org.bouncycastle.tls.TlsAuthentication;
import org.bouncycastle.tls.TlsClientProtocol;
import org.bouncycastle.tls.TlsCredentials;
import org.bouncycastle.tls.TlsFatalAlert;
import org.bouncycastle.tls.TlsFatalAlertReceived;
import org.bouncycastle.tls.TlsServerCertificate;
import org.bouncycastle.tls.crypto.TlsCryptoParameters;
import org.bouncycastle.tls.crypto.impl.bc.BcDefaultTlsCredentialedSigner;
import org.bouncycastle.tls.crypto.impl.bc.BcTlsCrypto;

/** One TLS 1.3 handshake, on a loopback socket. No process-wide security provider or session cache. */
final class AdbTls extends DefaultTlsClient implements TlsAuthentication {
    private final KeyPair keys;
    private final PublicKey expected;
    private X509Certificate leaf;
    private byte[] binding;

    private AdbTls(KeyPair keys, PublicKey expected) {
        super(new BcTlsCrypto(new SecureRandom()));
        this.keys = keys;
        this.expected = expected;
    }

    private TlsClientProtocol connect(Socket socket) throws IOException {
        if (!socket.getInetAddress().isLoopbackAddress()) throw new IOException("Local adbd required");
        TlsClientProtocol protocol = new TlsClientProtocol(socket.getInputStream(), socket.getOutputStream());
        protocol.connect(this);
        return protocol;
    }

    // Only a rejection sent by adbd can indicate lost client authorization.
    static boolean rejectedClientCertificate(Exception error) {
        if (!(error instanceof TlsFatalAlertReceived)) return false;
        switch (((TlsFatalAlertReceived) error).getAlertDescription()) {
            case AlertDescription.bad_certificate:
            case AlertDescription.certificate_unknown:
            case AlertDescription.certificate_revoked:
            case AlertDescription.certificate_expired:
            case AlertDescription.certificate_required:
            case AlertDescription.unknown_ca:
            case AlertDescription.access_denied:
                return true;
            default:
                return false;
        }
    }

    static X509Certificate probe(Socket socket) throws IOException {
        AdbTls probe = new AdbTls(null, null);
        try {
            probe.connect(socket);
        } catch (TlsFatalAlert e) {
            if (e.getAlertDescription() == AlertDescription.user_canceled && probe.leaf != null) return probe.leaf;
            throw e;
        }
        throw new IOException("No adbd certificate");
    }

    static TlsClientProtocol authenticate(Socket socket, KeyPair keys, PublicKey expected) throws IOException {
        return new AdbTls(Objects.requireNonNull(keys), Objects.requireNonNull(expected)).connect(socket);
    }

    static TlsClientProtocol pair(Socket socket, KeyPair keys, byte[] binding) throws IOException {
        AdbTls client = new AdbTls(Objects.requireNonNull(keys), null);
        client.binding = Objects.requireNonNull(binding);
        return client.connect(socket);
    }

    @Override protected ProtocolVersion[] getSupportedVersions() {
        return ProtocolVersion.TLSv13.only();
    }

    @Override public TlsAuthentication getAuthentication() { return this; }

    @Override public void notifyServerCertificate(TlsServerCertificate peer) throws IOException {
        Certificate chain = peer.getCertificate();
        if (chain.getLength() != 1) throw new TlsFatalAlert(AlertDescription.bad_certificate);
        try {
            byte[] der = chain.getCertificateAt(0).getEncoded();
            X509Certificate cert = (X509Certificate) CertificateFactory.getInstance("X.509")
                    .generateCertificate(new ByteArrayInputStream(der));
            if (keys == null) {
                leaf = cert;
                throw new TlsFatalAlert(AlertDescription.user_canceled);
            }
            PublicKey key = cert.getPublicKey();
            if (expected != null && !MessageDigest.isEqual(expected.getEncoded(), key.getEncoded()))
                throw new TlsFatalAlert(AlertDescription.bad_certificate);
            cert.checkValidity();
            cert.verify(key);
            leaf = cert;
        } catch (GeneralSecurityException e) {
            throw new TlsFatalAlert(AlertDescription.bad_certificate, e);
        }
    }

    @Override public TlsCredentials getClientCredentials(CertificateRequest request) throws IOException {
        if (keys == null || leaf == null) throw new TlsFatalAlert(AlertDescription.unexpected_message);
        BcTlsCrypto crypto = (BcTlsCrypto) getCrypto();
        SignatureAndHashAlgorithm scheme = null;
        for (Object algorithm : request.getSupportedSignatureAlgorithms()) {
            if (SignatureAndHashAlgorithm.rsa_pss_rsae_sha256.equals(algorithm)
                    || SignatureAndHashAlgorithm.rsa_pss_rsae_sha384.equals(algorithm)
                    || SignatureAndHashAlgorithm.rsa_pss_rsae_sha512.equals(algorithm)) {
                scheme = (SignatureAndHashAlgorithm) algorithm;
                break;
            }
        }
        if (scheme == null) throw new TlsFatalAlert(AlertDescription.handshake_failure);
        byte[] encoded = keys.getPrivateKey().getEncoded();
        if (encoded == null) throw new IOException("Missing local ADB key");
        try {
            CertificateEntry entry = new CertificateEntry(crypto.createCertificate(keys.getCertificate().getEncoded()), null);
            Certificate client = new Certificate(request.getCertificateRequestContext(), new CertificateEntry[]{entry});
            return new BcDefaultTlsCredentialedSigner(new TlsCryptoParameters(context), crypto,
                    PrivateKeyFactory.createKey(encoded), client, scheme);
        } catch (GeneralSecurityException e) {
            throw new IOException("Local certificate unavailable", e);
        } finally {
            java.util.Arrays.fill(encoded, (byte) 0);
        }
    }

    @Override public void notifyHandshakeComplete() throws IOException {
        super.notifyHandshakeComplete();
        if (leaf == null || keys == null) throw new TlsFatalAlert(AlertDescription.bad_certificate);
        if (binding != null) {
            byte[] material = context.exportKeyingMaterial("adb-label\0", null, binding.length);
            System.arraycopy(material, 0, binding, 0, binding.length);
            java.util.Arrays.fill(material, (byte) 0);
        }
    }
}
