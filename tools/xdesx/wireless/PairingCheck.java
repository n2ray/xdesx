package io.github.muntashirakon.adb;

import com.termux.x11.WirelessTlsCheck.Identity;
import java.io.*;
import java.net.*;
import java.util.concurrent.*;
import javax.net.ssl.*;
import java.nio.charset.StandardCharsets;
import android.net.ssl.SSLSockets;

/** Synthetic pairing peer on the emulator's loopback interface. Uses no device keys. */
public final class PairingCheck {
    private static void send(DataOutputStream out, int type, byte[] data) throws Exception {
        out.writeByte(1);
        out.writeByte(type);
        out.writeInt(data.length);
        out.write(data);
        out.flush();
    }

    private static byte[] read(DataInputStream in, int type) throws Exception {
        if (in.readUnsignedByte() != 1 || in.readUnsignedByte() != type) throw new AssertionError("packet type");
        int length = in.readInt();
        if (length <= 0 || length > 16384) throw new AssertionError("packet size");
        byte[] bytes = new byte[length];
        in.readFully(bytes);
        return bytes;
    }

    private static void run(Identity client, SSLContext tls, boolean correct) throws Exception {
        try (SSLServerSocket listener = (SSLServerSocket) tls.getServerSocketFactory().createServerSocket(
                0, 1, InetAddress.getByName("127.0.0.1"))) {
            listener.setNeedClientAuth(true);
            listener.setSoTimeout(8000);
            FutureTask<Void> task = new FutureTask<>(() -> {
                try (SSLSocket s = (SSLSocket) listener.accept()) {
                    s.setSoTimeout(8000);
                    s.startHandshake();
                    DataInputStream in = new DataInputStream(s.getInputStream());
                    DataOutputStream out = new DataOutputStream(s.getOutputStream());
                    byte[] binding = SSLSockets.exportKeyingMaterial(s, "adb-label\0", null, 64);
                    byte[] password = new byte[70];
                    System.arraycopy("123456".getBytes(StandardCharsets.US_ASCII), 0, password, 0, 6);
                    System.arraycopy(binding, 0, password, 6, 64);
                    PairingAuthCtx peer = PairingAuthCtx.createBob(password);
                    try {
                        send(out, 0, peer.getMsg());
                        if (!peer.initCipher(read(in, 0))) throw new AssertionError("pairing setup");
                        byte[] info = peer.decrypt(read(in, 1));
                        if (correct != (info != null)) throw new AssertionError("pairing code check");
                        if (correct && (info.length != 8192 || info[0] != 0)) throw new AssertionError("client info");
                        send(out, 1, peer.encrypt(new byte[8192]));
                    } finally {
                        peer.destroy();
                    }
                }
                return null;
            });
            new Thread(task).start();
            byte[] code = (correct ? "123456" : "654321").getBytes(StandardCharsets.US_ASCII);
            boolean accepted = false;
            try (PairingConnectionCtx ctx = new PairingConnectionCtx("127.0.0.1", listener.getLocalPort(), code,
                    client.keys.getPrivate(), client.cert, "test")) {
                ctx.start();
                accepted = true;
            } catch (IOException rejected) {
                if (correct) throw rejected;
            }
            task.get(10, TimeUnit.SECONDS);
            if (accepted != correct) throw new AssertionError("unexpected pairing state");
        }
    }

    public static void main(String[] args) throws Exception {
        Identity client = new Identity();
        SSLContext server = new Identity().server(client);
        run(client, server, true);
        run(client, server, false);
        run(client, server, true);
        System.out.println("PASS TLS-bound pairing, wrong code rejection and re-pair");
    }
}
