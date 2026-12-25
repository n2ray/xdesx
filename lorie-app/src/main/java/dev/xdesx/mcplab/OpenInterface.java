// SPDX-License-Identifier: GPL-3.0-only
package dev.xdesx.mcplab;

import org.json.JSONObject;
import org.json.JSONArray;
import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.security.*;
import java.util.UUID;
import java.util.concurrent.*;
import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;
import android.os.SystemClock;
import android.os.ParcelFileDescriptor;

/** Android-side v1. One authenticated Linux client, one live phone-approved worker.
 * The launcher's private pipes carry pairing data once. Never expose a shell or bind to a LAN. */
public final class OpenInterface {
    private final String host, apk, scope;
    private final byte[] key = new byte[32];
    private final SecureRandom rng = new SecureRandom();
    private Process child;
    private BufferedWriter commands;
    private BufferedReader pages;
    private String session;
    private volatile String fault;
    private volatile boolean restored;
    private Thread diagnostics;
    private volatile Socket active;
    private volatile boolean revoked;
    private volatile JSONObject approved = new JSONObject();
    private final ExecutorService reads = Executors.newSingleThreadExecutor();

    private OpenInterface(String host, String scope) throws Exception {
        if (!host.matches("io[.]github[.]n2ray[.]xdesx([.]aipreview)?") ||
                (scope != null && !validQuery(scope))) throw new IllegalArgumentException();
        this.host = host;
        this.scope = scope;
        Process path = new ProcessBuilder("pm", "path", "--user", "0", host).start();
        String line = new BufferedReader(new InputStreamReader(path.getInputStream())).readLine();
        if (path.waitFor() != 0 || line == null || !line.startsWith("package:/data/app/") ||
                !line.endsWith("/base.apk")) throw new IOException();
        apk = line.substring(8);
        rng.nextBytes(key);
    }

    private static boolean validQuery(String query) {
        return !query.isBlank() && query.length() <= 64 && !query.matches("(?s).*[\\p{Cc}\\p{Cf}].*");
    }

    private static JSONObject error(String code) throws Exception {
        return new JSONObject().put("error", code);
    }

    private void start(String app) throws Exception {
        fault = "SESSION_ENDED";
        restored = false;
        ProcessBuilder pb = new ProcessBuilder("app_process", "/", "dev.xdesx.mcplab.Research",
                app, host);
        String entry = System.getenv("CLASSPATH");
        pb.environment().put("CLASSPATH", entry.equals(apk) ? apk : entry + ":" + apk);
        child = pb.start();
        commands = new BufferedWriter(new OutputStreamWriter(child.getOutputStream(), StandardCharsets.UTF_8));
        pages = new BufferedReader(new InputStreamReader(child.getInputStream(), StandardCharsets.UTF_8));
        BufferedReader errs = new BufferedReader(new InputStreamReader(child.getErrorStream()));
        diagnostics = new Thread(() -> {
            try (BufferedReader stream = errs) {
                String line;
                while ((line = stream.readLine()) != null) {
                    if (line.equals("RESTORED")) restored = true;
                    if (line.equals("PHONE_DENIED") || line.equals("APP_ALREADY_OPEN") || line.matches("AUDIO_BLOCKED [A-Z_]+"))
                        fault = line.replace(' ', '_');
                }
            } catch (IOException ignored) {}
        });
        diagnostics.start();
        session = UUID.randomUUID().toString().substring(0, 12);
    }

    private boolean stop() throws Exception {
        if (child == null) return true;
        try { commands.close(); } catch (IOException ignored) {}
        if (!child.waitFor(12, TimeUnit.SECONDS)) {
            child.destroyForcibly();
            child.waitFor(2, TimeUnit.SECONDS);
        }
        diagnostics.join(1000);
        boolean clean = !child.isAlive() && child.exitValue() == 0 && restored;
        pages.close();
        child = null;
        session = null;
        return clean;
    }

    private JSONObject dispatch(JSONObject in) throws Exception {
        if (child != null && !child.isAlive()) stop();
        String op = in.optString("op");
        JSONObject apps = approved;
        if (op.equals("status")) return new JSONObject().put("api", 1).put("busy", child != null)
                .put("allowedCount", apps.length()).put("generic", scope == null);
        if (op.equals("apps")) {
            String filter = in.optString("filter").toLowerCase(java.util.Locale.ROOT);
            int offset = Math.max(0, in.optInt("offset", 0)), count = 0;
            JSONArray items = new JSONArray();
            for (java.util.Iterator<String> it = apps.keys(); it.hasNext();) {
                String pkg = it.next(), name = apps.getString(pkg);
                if (!(pkg + " " + name).toLowerCase(java.util.Locale.ROOT).contains(filter)) continue;
                if (count++ < offset || items.length() >= 30) continue;
                items.put(new JSONObject().put("package", pkg).put("name", name)
                        .put("search", PlatformPackage.hasSearch(pkg)));
            }
            return new JSONObject().put("items", items).put("count", count).put("offset", offset);
        }
        JSONObject cmd = new JSONObject();
        boolean opening = op.equals("open");
        if (opening) {
            String app;
            try { app = PlatformPackage.resolve(in.optString("app")); }
            catch (IllegalArgumentException invalid) { return error("INVALID_PACKAGE"); }
            String query = in.optString("query");
            if (!apps.has(app)) return error("APP_NOT_ALLOWED");
            if ((!query.isEmpty() && (!PlatformPackage.hasSearch(app) || !validQuery(query))) ||
                    (scope != null && !scope.equals(query))) return error("OUT_OF_SCOPE");
            if (child != null) return error("BUSY");
            start(app);
            cmd.put("op", "search").put("query", query);
        } else {
            if (session == null || !session.equals(in.optString("session"))) return error("INVALID_SESSION");
            if (op.equals("close")) return stop() ? new JSONObject().put("closed", true)
                    .put("audioRestored", true) : error("CHECK_RECOVERY");
            if (!op.equals("observe")) {
                int ref = op.equals("back") ? 1 : in.optInt("ref", -1);
                String rev = in.optString("rev");
                if (!op.matches("click|next|prev|back|input") || ref < 1 || ref > 900 ||
                        !rev.matches("[0-9a-f]{8}-[0-9a-f]{4}")) return error("INVALID_ACTION");
                if (op.equals("input")) {
                    String value = in.optString("text");
                    if (value.length() > 256 || value.matches("(?s).*[\\p{Cc}].*")) return error("INVALID_TEXT");
                    cmd.put("text", value);
                }
                cmd.put("ref", ref).put("rev", rev);
            }
            cmd.put("op", op);
        }
        try {
            commands.write(cmd.toString());
            commands.newLine();
            commands.flush();
            Future<String> reply = reads.submit(pages::readLine);
            String line = reply.get(opening ? 60 : 18, TimeUnit.SECONDS);
            if (line == null || line.length() > 65536) throw new IOException();
            return new JSONObject(line).put("session", session);
        } catch (Exception failure) {
            stop();
            return error(failure instanceof TimeoutException ? "WORKER_TIMEOUT" : fault);
        }
    }

    private byte[] sign(int tag, byte[] challenge, byte[] payload) throws Exception {
        Mac mac = Mac.getInstance("HmacSHA256");
        mac.init(new SecretKeySpec(key, "HmacSHA256"));
        mac.update((byte)tag);
        mac.update(challenge);
        return mac.doFinal(payload);
    }

    private void serve(Socket client) throws Exception {
        client.setSoTimeout(2000);
        DataInputStream input = new DataInputStream(client.getInputStream());
        DataOutputStream output = new DataOutputStream(client.getOutputStream());
        byte[] challenge = new byte[64], tag = new byte[32];
        rng.nextBytes(challenge);
        input.readFully(challenge, 0, 32);
        output.write(challenge, 32, 32);
        output.write(sign(1, challenge, new byte[0]));
        int length = input.readInt();
        if (length <= 0 || length > 1024) return;
        byte[] bytes = new byte[length];
        input.readFully(bytes);
        input.readFully(tag);
        if (!MessageDigest.isEqual(tag, sign(2, challenge, bytes))) return;
        JSONObject request = new JSONObject(new String(bytes, StandardCharsets.UTF_8));
        if (revoked) return;
        JSONObject result = dispatch(request);
        if (revoked) return;
        byte[] reply = result.toString().getBytes(StandardCharsets.UTF_8);
        output.writeInt(reply.length);
        output.write(reply);
        output.write(sign(3, challenge, reply));
    }

    /** Built-in shell only. PhoneLink applies the current phone policy for every request. */
    public static void serveGuest(String host, ParcelFileDescriptor lifetime) {
        try (ParcelFileDescriptor fd = lifetime;
             FileInputStream owner = new FileInputStream(fd.getFileDescriptor());
             FileOutputStream pairing = new FileOutputStream(fd.getFileDescriptor())) {
            new OpenInterface(host, null).run(owner, pairing);
        } catch (Exception | LinkageError unavailable) {
            // The phone detects EOF. Do not log queries, credentials or application content.
        }
    }

    private void run(InputStream lifetime, OutputStream pairing) throws Exception {
        try (ServerSocket listener = new ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"))) {
            listener.setSoTimeout(1000);
            long deadline = SystemClock.elapsedRealtime() + 900000;
            BufferedReader updates = new BufferedReader(new InputStreamReader(lifetime, StandardCharsets.UTF_8));
            if (scope == null) {
                String first = updates.readLine();
                if (first == null) return;
                approved = new JSONObject(first);
            } else {
                // Legacy one-keyword developer bridge. The phone provider still applies its own allowlist.
                approved = new JSONObject().put(PlatformPackage.XHS, "Xiaohongshu")
                        .put(PlatformPackage.DOUYIN, "Douyin");
            }
            // Only the trusted launcher reads this first line and provisions the guest privately.
            String config = new JSONObject().put("port", listener.getLocalPort())
                    .put("key", android.util.Base64.encodeToString(key, android.util.Base64.NO_WRAP)).toString();
            pairing.write((config + "\n").getBytes(StandardCharsets.UTF_8));
            pairing.flush();
            Thread owner = new Thread(() -> {
                try {
                    if (scope != null) lifetime.read();
                    else {
                        String line;
                        while ((line = updates.readLine()) != null) approved = new JSONObject(line);
                    }
                } catch (Exception closed) { /* revoke */ }
                revoked = true;
                try { listener.close(); } catch (IOException ignored) {}
                Socket current = active;
                if (current != null) try { current.close(); } catch (IOException ignored) {}
            });
            owner.setDaemon(true);
            owner.start();
            while (!listener.isClosed() && (scope == null || SystemClock.elapsedRealtime() < deadline)) {
                try (Socket client = listener.accept()) {
                    active = client;
                    if (!revoked) serve(client);
                } catch (IOException ignored) {
                    // An unauthenticated or disconnected client must not terminate another session.
                } catch (Exception invalid) {
                    stop();
                } finally {
                    active = null;
                }
            }
        } finally {
            stop();
            reads.shutdownNow();
        }
    }

    public static void main(String[] args) {
        try {
            // Read a single length-prefixed scope without buffering the lifetime pipe.
            DataInputStream input = new DataInputStream(System.in);
            int length = input.readUnsignedShort();
            if (length < 1 || length > 256) throw new IOException();
            byte[] data = new byte[length];
            input.readFully(data);
            new OpenInterface(args[0], new String(data, StandardCharsets.UTF_8)).run(System.in, System.out);
            System.exit(0);
        } catch (Exception | LinkageError failure) {
            System.err.println("OPEN_INTERFACE_STOPPED " + failure.getClass().getSimpleName());
            System.exit(1);
        }
    }
}
