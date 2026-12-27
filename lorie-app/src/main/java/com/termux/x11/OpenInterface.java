// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.os.ParcelFileDescriptor;
import android.os.SystemClock;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.Iterator;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.locks.ReentrantLock;
import java.util.function.BooleanSupplier;

import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

/** Between the xdesx command in Ubuntu and one OpenWorker, in the shell service. The command signs every request with a key
 *  that only the app and its Ubuntu have. The app holds the other end of {@code link}: it sends the allowlist and "stop",
 *  answers what only it can do, and its death ends everything. Never a shell, never on the network. */
final class OpenInterface {
    private static final int REQUEST = 64 * 1024, REPLY = 8 * 1024 * 1024;
    private static final String END = "";

    private final byte[] key = new byte[32];
    private final SecureRandom random = new SecureRandom();
    private final Runnable taken;
    private final BooleanSupplier elsewhere;
    private final BlockingQueue<JSONObject> answers = new ArrayBlockingQueue<>(4);
    private OutputStream app;
    private int asked;
    private volatile JSONObject allowed = new JSONObject();
    private volatile boolean closed;
    /** One command at a time works on the session, in the order they came. */
    private final ReentrantLock turn = new ReentrantLock(true);

    /** The running session. {@code fault} says why it ended, for the next command that names it. */
    private volatile Process worker;
    private volatile String pkg, fault;
    private volatile boolean restored;
    private boolean soundBack = true;
    private volatile String session = "";
    private String ended = "";
    private BufferedWriter commands;
    private BlockingQueue<String> pages;
    private Thread errors;
    private int display, width, height;

    private OpenInterface(Runnable taken, BooleanSupplier elsewhere) {
        this.taken = taken;
        this.elsewhere = elsewhere;
        random.nextBytes(key);
    }

    private static JSONObject error(String code) throws Exception { return new JSONObject().put("error", code); }

    // ---- the app's end

    private synchronized void tell(JSONObject line) throws IOException {
        app.write((line + "\n").getBytes(StandardCharsets.UTF_8));
        app.flush();
    }

    private JSONObject ask(String what, JSONObject request) throws Exception {
        int id = ++asked;
        answers.clear();
        tell(request.put("ask", what).put("id", id));
        for (long end = System.nanoTime() + 15_000_000_000L; ; ) {
            JSONObject answer = answers.poll(end - System.nanoTime(), TimeUnit.NANOSECONDS);
            if (answer == null) return error("PHONE_TIMEOUT");
            if (answer.optInt("id") == id) return answer;
        }
    }

    private void heard(JSONObject line) {
        if (line.has("id")) answers.offer(line);
        JSONObject apps = line.optJSONObject("apps");
        if (apps != null) allowed = apps;
        String running = pkg;
        if (line.optBoolean("stop")) halt("STOPPED_BY_USER");
        else if (running != null && !allowed.has(running)) halt("APP_NOT_ALLOWED");
    }

    /** From any thread, also in the middle of a command. The guard restores the sound when the worker is gone. */
    private void halt(String why) {
        fault = why;
        Process running = worker;
        if (running != null) running.destroy();
    }

    // ---- handing the app to a window of the desktop

    private static final class Handoff {
        final String pkg;
        final int from;
        final BlockingQueue<Boolean> done = new ArrayBlockingQueue<>(1);
        Handoff(String pkg, int from) { this.pkg = pkg; this.from = from; }
    }
    private static volatile Handoff handoff;

    private static volatile long showing;
    /** A desktop window may just be coming up or closing because of an agent, not the user. */
    static boolean showing() { return SystemClock.uptimeMillis() < showing; }

    /** InjectorService, before it starts an app in a desktop window: the display to take the running one from, or -1. */
    static int waiting(String pkg) {
        Handoff now = handoff;
        return now != null && now.pkg.equals(pkg) ? now.from : -1;
    }
    static void moved(boolean ok) {
        Handoff now = handoff;
        handoff = null;
        if (now != null) now.done.offer(ok);
    }

    private JSONObject show() throws Exception {
        Handoff mine = new Handoff(pkg, display);
        handoff = mine;
        long before = showing; // a file just asked for may still be opening
        try {
            showing = SystemClock.uptimeMillis() + 30_000;
            // On the desktop the window opens without the keyboard: the user may be typing in another one
            JSONObject answer = ask("show", new JSONObject().put("app", pkg).put("width", width).put("height", height)
                    .put("quiet", !elsewhere.getAsBoolean()));
            if (answer.has("error")) return error(answer.getString("error"));
            Boolean ok = mine.done.poll(15, TimeUnit.SECONDS);
            if (!Boolean.TRUE.equals(ok)) return error("SHOW_FAILED");
        } finally {
            handoff = null;
            showing = Math.max(before, SystemClock.uptimeMillis() + 2000);
        }
        stop("shown");
        fault = "SESSION_ENDED"; // the worker may have seen the app leave first
        return new JSONObject().put("shown", true).put("soundRestored", soundBack);
    }

    // ---- the session

    private void start(int dpi) throws Exception {
        restored = false;
        Process child = new ProcessBuilder("app_process", "/", OpenWorker.class.getName(), pkg, "" + width, "" + height, "" + dpi).start();
        commands = new BufferedWriter(new OutputStreamWriter(child.getOutputStream(), StandardCharsets.UTF_8));
        BlockingQueue<String> lines = pages = new ArrayBlockingQueue<>(4);
        BufferedReader out = new BufferedReader(new InputStreamReader(child.getInputStream(), StandardCharsets.UTF_8));
        new Thread(() -> {
            try { for (String line; (line = out.readLine()) != null; ) lines.put(line); }
            catch (IOException | InterruptedException gone) { /* END says so */ }
            lines.offer(END);
        }, "xdesx-open-pages").start();
        BufferedReader err = new BufferedReader(new InputStreamReader(child.getErrorStream()));
        errors = new Thread(() -> {
            try {
                for (String line; (line = err.readLine()) != null; ) {
                    if (line.equals("RESTORED")) restored = true;
                    if (line.matches("FAULT [A-Z_]+") && "SESSION_ENDED".equals(fault)) fault = line.substring(6);
                }
            } catch (IOException gone) { /* the process ended */ }
            // Also when nobody asked: it crashed, or the user stopped it
            try { tell(new JSONObject(java.util.Collections.singletonMap("ended", true))); }
            catch (IOException gone) { /* so did the app */ }
        }, "xdesx-open-errors");
        errors.start();
        session = UUID.randomUUID().toString().substring(0, 8);
        worker = child;
        // The user was quicker: halt() had no worker to end yet
        if (!allowed.has(pkg)) halt("APP_NOT_ALLOWED");
        else if (closed || !"SESSION_ENDED".equals(fault)) child.destroy();
    }

    /** Leaves in {@code soundBack} whether the app has its sound back. */
    private void stop(String how) throws Exception {
        Process child = worker;
        if (child == null) return;
        try {
            if (how.equals("shown")) commands.write("{\"op\":\"shown\"}\n");
            commands.close();
        } catch (IOException gone) { /* it ended by itself */ }
        if (!child.waitFor(15, TimeUnit.SECONDS)) child.destroyForcibly();
        errors.join(1000);
        soundBack = restored || recover();
        errors.join(1000); // it tells the app "ended", which must not reach it after the next session's start
        worker = null;
        pkg = null;
        ended = session;
        session = "";
    }

    /** The sound guard, session.sh. The worker holds one, and one cleans up after a crash. */
    static ProcessBuilder guard(String... args) throws Exception {
        String paths = System.getenv("CLASSPATH");
        byte[] script;
        try (java.util.zip.ZipFile apk = new java.util.zip.ZipFile(paths.substring(paths.lastIndexOf(':') + 1))) {
            java.util.zip.ZipEntry entry = apk.getEntry("assets/ai/session.sh");
            script = new byte[(int) entry.getSize()];
            new DataInputStream(apk.getInputStream(entry)).readFully(script);
        }
        java.util.List<String> all = new java.util.ArrayList<>(java.util.List.of("sh", "-c", new String(script, StandardCharsets.UTF_8), "xdesx-audio"));
        all.addAll(java.util.List.of(args));
        return new ProcessBuilder(all);
    }

    private static boolean recover() throws Exception {
        Process guard = guard("recover").start();
        guard.getOutputStream().close();
        return guard.waitFor(20, TimeUnit.SECONDS) && guard.exitValue() == 0;
    }

    private JSONObject command(JSONObject request, int seconds) throws Exception {
        String line = END;
        try {
            commands.write(request.toString());
            commands.newLine();
            commands.flush();
            line = pages.poll(seconds, TimeUnit.SECONDS);
        } catch (IOException gone) { /* as END */ }
        if (line != null && !line.equals(END)) return new JSONObject(line).put("session", session);
        if (line == null) halt("TIMEOUT");
        stop("closed");
        return error(fault).put("soundRestored", soundBack);
    }

    private JSONObject open(JSONObject in) throws Exception {
        String wanted = in.optString("app"), url = in.optString("url");
        if (!allowed.has(wanted)) return error("APP_NOT_ALLOWED");
        if (url.length() > 4096 || url.matches("(?s).*[\\p{Cc}\\s].*") || (!url.isEmpty() && !url.matches("[a-zA-Z][a-zA-Z0-9+.-]*:.+")))
            return error("INVALID_URL");
        if (worker != null) return error("BUSY").put("session", session).put("app", pkg);
        fault = "SESSION_ENDED";
        JSONObject screen = ask("open", new JSONObject().put("app", wanted).put("file", in.optString("file")).put("as", in.optString("as")));
        if (screen.has("error")) {
            tell(new JSONObject().put("ended", true)); // an answer that came too late counts as a session there
            screen.remove("id");
            return screen;
        }
        width = screen.getInt("width");
        height = screen.getInt("height");
        pkg = wanted;
        start(screen.getInt("dpi"));
        JSONObject view = command(new JSONObject().put("op", "open").put("url", url)
                .putOpt("give", screen.optJSONObject("give")).putOpt("wait", in.optJSONArray("wait")).put("image", in.optBoolean("image")), 55);
        display = view.optInt("display", -1);
        view.remove("display");
        if (view.remove("taken") != null) {
            showing = SystemClock.uptimeMillis() + 2000;
            taken.run();
        }
        return view;
    }

    /** What needs no turn, null for all else. */
    private JSONObject about(JSONObject in) throws Exception {
        switch (in.optString("op")) {
            case "status":
                JSONObject status = new JSONObject().put("apps", allowed.length());
                String now = session, running = pkg;
                return worker == null || now.isEmpty() || running == null ? status : status.put("session", now).put("app", running);
            case "apps":
                String filter = in.optString("filter").toLowerCase(Locale.ROOT);
                JSONArray items = new JSONArray();
                JSONObject apps = allowed;
                for (Iterator<String> it = apps.keys(); it.hasNext(); ) {
                    String name = it.next(), label = apps.getString(name);
                    if ((name + " " + label).toLowerCase(Locale.ROOT).contains(filter))
                        items.put(new JSONObject().put("id", name).put("name", label));
                }
                return new JSONObject().put("items", items);
            default:
                return null;
        }
    }

    /** Null when the client did not wait for its turn: nobody would know that the command was done. */
    private JSONObject inTurn(Socket client, JSONObject in) throws Exception {
        if (!turn.tryLock()) {
            JSONObject known = about(in);
            if (known != null) return known;
            turn.lock();
        }
        try {
            if (closed) return null;
            client.setSoTimeout(1);
            try { if (client.getInputStream().read() < 0) return null; }
            catch (SocketTimeoutException there) { /* it says nothing more, and waits */ }
            return dispatch(in);
        } finally {
            turn.unlock();
        }
    }

    private JSONObject dispatch(JSONObject in) throws Exception {
        if (worker != null && !worker.isAlive()) stop("closed");
        JSONObject known = about(in);
        if (known != null) return known;
        String op = in.optString("op");
        switch (op) {
            case "file":
                long before = showing;
                showing = SystemClock.uptimeMillis() + 10_000;
                JSONObject file = ask("file", new JSONObject().put("path", in.getString("path")).put("quiet", !elsewhere.getAsBoolean()));
                if (file.has("waiting") || file.has("error")) showing = before; // no window comes now
                return file;
            case "open":
                return open(in);
        }
        String named = in.optString("session");
        if (worker == null || !named.equals(session))
            return named.isEmpty() || !named.equals(ended) ? error("NO_SESSION") : error(fault).put("soundRestored", soundBack);
        switch (op) {
            case "close":
                stop("closed");
                return new JSONObject().put("closed", true).put("soundRestored", soundBack);
            case "show":
                return show();
            case "see": case "click": case "drag": case "type": case "key": case "scroll": case "back":
                return command(in, 40);
            default:
                return error("UNKNOWN_COMMAND");
        }
    }

    // ---- the command's end

    private byte[] sign(int tag, byte[] challenge, byte[] payload) throws Exception {
        Mac mac = Mac.getInstance("HmacSHA256");
        mac.init(new SecretKeySpec(key, "HmacSHA256"));
        mac.update((byte) tag);
        mac.update(challenge);
        return mac.doFinal(payload);
    }

    private void serve(Socket client) throws Exception {
        client.setSoTimeout(2000);
        DataInputStream input = new DataInputStream(client.getInputStream());
        DataOutputStream output = new DataOutputStream(client.getOutputStream());
        byte[] challenge = new byte[64], tag = new byte[32];
        random.nextBytes(challenge);
        input.readFully(challenge, 0, 32);
        output.write(challenge, 32, 32);
        output.write(sign(1, challenge, new byte[0]));
        int length = input.readInt();
        if (length <= 0 || length > REQUEST) return;
        byte[] bytes = new byte[length];
        input.readFully(bytes);
        input.readFully(tag);
        if (!MessageDigest.isEqual(tag, sign(2, challenge, bytes))) return;
        JSONObject result;
        try { result = inTurn(client, new JSONObject(new String(bytes, StandardCharsets.UTF_8))); }
        catch (org.json.JSONException invalid) { result = error("INVALID_REQUEST"); }
        if (result == null) return;
        byte[] reply = result.toString().getBytes(StandardCharsets.UTF_8);
        if (reply.length > REPLY) reply = error("REPLY_TOO_LARGE").toString().getBytes(StandardCharsets.UTF_8);
        output.writeInt(reply.length);
        output.write(reply);
        output.write(sign(3, challenge, reply));
    }

    private void serve(ServerSocket listener) {
        while (!closed) {
            try (Socket client = listener.accept()) {
                serve(client);
            } catch (IOException lost) {
                // A client that left or could not sign. The session goes on.
            } catch (Exception | LinkageError failure) {
                // Ends all of it, the app starts it anew. No message: it could quote a request.
                android.util.Log.w("XdesxOpen", "failed: " + failure.getClass().getName());
                closed = true;
                halt("SESSION_ENDED");
                try { listener.close(); } catch (IOException ignored) {}
            }
        }
    }

    /** @param taken runs when a session took back the app of a desktop window, which then has to close
     *  @param elsewhere whether the user is in another app of the phone */
    static void serveGuest(ParcelFileDescriptor link, Runnable taken, BooleanSupplier elsewhere) {
        try (ParcelFileDescriptor fd = link;
             FileInputStream in = new FileInputStream(fd.getFileDescriptor());
             FileOutputStream out = new FileOutputStream(fd.getFileDescriptor())) {
            new OpenInterface(taken, elsewhere).run(in, out);
        } catch (Exception | LinkageError failure) {
            // The app sees the end of the link. No message: it could quote a request.
            android.util.Log.w("XdesxOpen", "ended: " + failure.getClass().getName());
        }
    }

    private void run(InputStream in, OutputStream out) throws Exception {
        app = out;
        BufferedReader lines = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8));
        try (ServerSocket listener = new ServerSocket(0, 8, InetAddress.getByName("127.0.0.1"))) {
            String first = lines.readLine();
            if (first == null) return;
            heard(new JSONObject(first));
            // A worker's guard survives almost anything, a phone that was switched off it does not
            recover();
            tell(new JSONObject().put("port", listener.getLocalPort())
                    .put("key", android.util.Base64.encodeToString(key, android.util.Base64.NO_WRAP)));
            Thread owner = new Thread(() -> {
                try { for (String line; (line = lines.readLine()) != null; ) heard(new JSONObject(line)); }
                catch (Exception gone) { /* the app is gone */ }
                closed = true;
                halt("SESSION_ENDED");
                try { listener.close(); } catch (IOException ignored) {}
            }, "xdesx-open-app");
            owner.setDaemon(true);
            owner.start();
            // Several at once: while one command waits for a text, the others must get through the handshake
            for (int i = 0; i < 7; i++) {
                Thread more = new Thread(() -> serve(listener), "xdesx-open-client");
                more.setDaemon(true);
                more.start();
            }
            serve(listener);
        } finally {
            turn.lock();
            try { stop("closed"); } catch (IOException gone) { /* nobody to tell */ }
            finally { turn.unlock(); }
        }
    }
}
