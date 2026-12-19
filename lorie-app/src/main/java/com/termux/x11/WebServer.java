package com.termux.x11;

import android.content.Context;
import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.Base64;
import android.util.Log;
import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.NetworkInterface;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.function.Consumer;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The web display: any browser on the network opens http://phone:47150 and gets xdesx's display as a receiver would,
 * with the phone's sound. Over Wi-Fi, the phone's hotspot, a USB cable (USB tethering, NCM for iPad and Mac) or
 * Tailscale.
 *
 * The user turns it on for as long as they need it and it ends with xdesx; it is never remembered. There is no code and
 * no encryption: whoever can reach the address while it is on sees the desktop. What a browser sends is input only
 * once the user has allowed that browser on the phone.
 *
 * The WebSocket carries the wireless display protocol, see WirelessDisplay.startWeb.
 */
final class WebServer {
    private static final String TAG = "XdesxWeb";
    private static final int PORT = WebAddress.PORT;
    private static final String WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    private static final int HEADER_MAX = 16384, REQUEST_TIMEOUT_MS = 15000;
    /** Until a stream starts: all of a connection's requests, and its hello, must be done by then. */
    private static final int CONNECTION_MS = 60000, HELLO_MS = 15000;
    /** Tenths of a second to wait for the session before answering busy. */
    private static final int BUSY_WAITS = 20;
    /** Before the stream there is only the hello. */
    private static final int SMALL_MESSAGE = 8192, STREAM_MESSAGE = 1 << 20;
    /** Connections without a stream at a time, all and from one address. More are closed at once. */
    private static final int MAX_OPEN = 16, MAX_OPEN_PER_ADDRESS = 4;
    private static final long ALLOWED_REFRESH_MS = 5000;

    private static WebServer instance;

    private final Context context;
    private final Handler ui = new Handler(Looper.getMainLooper());
    /** Takes messages for the user, on the main thread. Null while xdesx has no desktop open: nothing is served then. */
    private volatile Consumer<String> listener;
    private volatile ServerSocket server;

    // Connections without a stream, under openLock
    private final Object openLock = new Object();
    private int open;
    private final Map<String, Integer> openPerAddress = new HashMap<>();

    /** Local addresses the server answers on: those addresses() lists. Loopback is refused: the phone itself is not a viewer. */
    private volatile java.util.Set<String> allowed = java.util.Collections.emptySet();
    private volatile long allowedAt;
    private byte[] iconPng;

    static synchronized WebServer get(Context c) {
        if (instance == null) instance = new WebServer(c.getApplicationContext());
        return instance;
    }

    private WebServer(Context c) {
        context = c;
    }

    void setListener(Consumer<String> l) {
        listener = l;
    }

    boolean isRunning() {
        return server != null;
    }

    /**
     * Starts listening; nothing when already running. Call it while xdesx is in front (turning the switch on): it also starts DesktopService in the foreground and keeps it there while the web display
     * is on, so a browser that connects while the phone is locked or xdesx is in the background can start streaming.
     * Android 12+ refuses to start a foreground service from the background (ForegroundServiceStartNotAllowedException).
     */
    synchronized void start() {
        keepService();
        if (server != null) return;
        try {
            ServerSocket s = new ServerSocket();
            s.setReuseAddress(true);
            s.bind(new InetSocketAddress(PORT));
            server = s;
        } catch (IOException e) {
            Log.w(TAG, "listen", e);
            final String why = e.getMessage();
            ui.post(() -> {
                Consumer<String> l = listener;
                if (l != null) l.accept(context.getString(com.termux.x11.app.R.string.xd_web_no_port, PORT, why));
            });
            // The service was kept for a display that is not listening after all
            ui.post(() -> DesktopService.stopIfIdle(context));
            return;
        }
        final ServerSocket s = server;
        new Thread(() -> accept(s), "xdesk-web-accept").start();
    }

    /** Main thread. Ends a browser's session at once: a receiver's may start right after. */
    synchronized void stop() {
        ServerSocket s = server;
        server = null;
        if (s != null) {
            try {
                s.close();
            } catch (IOException ignored) { }
        }
        WirelessDisplay w = WirelessDisplay.get(context);
        if (w.isWeb() && w.isActive()) w.stop();
        ui.post(() -> DesktopService.stopIfIdle(context));
    }

    /** A browser's stream ended: the service stays, with the web display's own notification again. */
    void sessionEnded() {
        ui.post(() -> {
            if (server != null) keepService();
        });
    }

    private void keepService() {
        try {
            context.startForegroundService(new android.content.Intent(context, DesktopService.class)
                .putExtra(DesktopService.EXTRA_TITLE, context.getString(com.termux.x11.app.R.string.xd_web_service_title)));
        } catch (RuntimeException e) {
            // In the background after all: the stream then starts only while xdesx is in front
            Log.w(TAG, "foreground service", e);
        }
    }

    // --- 地址：无线、热点、有线（USB 网络共享） ---

    /** IPv4 addresses a browser can reach, Wi-Fi first. */
    static List<WebAddress> addresses() {
        List<WebAddress> list = new ArrayList<>();
        try {
            for (NetworkInterface n : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!n.isUp() || n.isLoopback()) continue;
                for (InetAddress a : Collections.list(n.getInetAddresses())) {
                    WebAddress found = WebAddress.of(n.getName(), a);
                    if (found != null) list.add(found);
                }
            }
        } catch (IOException | RuntimeException ignored) { }
        Collections.sort(list, (a, b) -> a.kind - b.kind);
        return list;
    }

    // --- HTTP ---

    private void accept(ServerSocket s) {
        int backoff = 50;
        while (server == s) {
            final Socket c;
            try {
                c = s.accept();
                backoff = 50;
            } catch (IOException e) {
                if (server != s || s.isClosed()) break;
                // EMFILE, ECONNABORTED and the like pass: wait a little and go on
                Log.w(TAG, "accept: " + e);
                android.os.SystemClock.sleep(backoff);
                backoff = Math.min(backoff * 2, 2000);
                continue;
            } catch (RuntimeException e) {
                Log.w(TAG, "accept", e);
                break;
            }
            final String ip = c.getInetAddress().getHostAddress();
            // Only on the addresses the user is shown: not other VPNs, mobile data or IPv6
            if (!allowedLocal(c.getLocalAddress()) || !enter(ip)) {
                closeQuietly(c);
                continue;
            }
            try {
                new Thread(() -> serve(c, ip), "xdesk-web-client").start();
            } catch (Throwable t) {
                // Out of threads or memory: drop this one, keep serving
                leave(ip);
                closeQuietly(c);
            }
        }
        // Ended by an error, not by stop(): give the port back and show the web display as off until it starts again
        synchronized (this) {
            if (server == s) {
                server = null;
                try {
                    s.close();
                } catch (IOException ignored) { }
            }
        }
    }

    private boolean allowedLocal(InetAddress local) {
        if (local == null || local.isLoopbackAddress()) return false;
        long now = android.os.SystemClock.uptimeMillis();
        // Stale, or a new address (Wi-Fi changed, tethering turned on); not for every refused connection
        boolean known = allowed.contains(local.getHostAddress());
        if (now - allowedAt > ALLOWED_REFRESH_MS || (!known && now - allowedAt > 500)) {
            java.util.Set<String> a = new java.util.HashSet<>();
            for (WebAddress x : addresses()) a.add(x.host);
            allowed = a;
            allowedAt = now;
        }
        return allowed.contains(local.getHostAddress());
    }

    private String appVersion() {
        try {
            return context.getPackageManager().getPackageInfo(context.getPackageName(), 0).versionName;
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            return "";
        }
    }

    private boolean enter(String ip) {
        synchronized (openLock) {
            int mine = openPerAddress.containsKey(ip) ? openPerAddress.get(ip) : 0;
            if (open >= MAX_OPEN || mine >= MAX_OPEN_PER_ADDRESS) return false;
            open++;
            openPerAddress.put(ip, mine + 1);
            return true;
        }
    }

    private void leave(String ip) {
        synchronized (openLock) {
            open = Math.max(0, open - 1);
            Integer mine = openPerAddress.get(ip);
            if (mine == null || mine <= 1) openPerAddress.remove(ip);
            else openPerAddress.put(ip, mine - 1);
        }
    }

    private void serve(Socket c, String ip) {
        boolean handedOver = false;
        // Everything before the stream ends by then, however slowly the client sends
        final long deadline = System.currentTimeMillis() + CONNECTION_MS;
        try {
            InputStream in = new BufferedInputStream(c.getInputStream(), 16384);
            OutputStream out = new BufferedOutputStream(c.getOutputStream(), 65536);
            // One request per connection: an idle keep-alive connection would count as open, and after a reload those
            // of the old page used up the limit, so the page's WebSocket was closed at once for up to a minute
            c.setSoTimeout(REQUEST_TIMEOUT_MS);
            Map<String, String> h = new HashMap<>();
            String[] request = readRequest(in, h, deadline);
            if (request == null) return;
            String path = request[1];
            int q = path.indexOf('?');
            if (q >= 0) path = path.substring(0, q);
            if (!"GET".equals(request[0])) {
                respond(out, 405, "text/plain", "method".getBytes(StandardCharsets.UTF_8));
                return;
            }
            if ("/ws".equals(path) && "websocket".equalsIgnoreCase(h.get("upgrade"))) {
                handedOver = webSocket(c, ip, in, out, h);
                return;
            }
            byte[] body;
            String type;
            if (!WebAddress.asks(h.get("host"), null, c.getLocalAddress())) path = "";
            switch (path) {
                case "/": body = asset("index.html"); type = "text/html; charset=utf-8"; break;
                case "/xdesx.js": body = asset("xdesx.js"); type = "text/javascript; charset=utf-8"; break;
                case "/xdesx.css": body = asset("xdesx.css"); type = "text/css; charset=utf-8"; break;
                case "/manifest.webmanifest": body = asset("manifest.webmanifest"); type = "application/manifest+json"; break;
                case "/awake.mp4": body = asset("awake.mp4"); type = "video/mp4"; break;
                case "/icon.png": body = icon(); type = "image/png"; break;
                default: body = null; type = null;
            }
            if (body == null) respond(out, 404, "text/plain", "not found".getBytes(StandardCharsets.UTF_8));
            else respond(out, 200, type, body);
        } catch (SocketTimeoutException ignored) {
        } catch (IOException e) {
            Log.i(TAG, "client: " + e);
        } catch (RuntimeException e) {
            // Nothing a client sends may take xdesx down with it
            Log.w(TAG, "client", e);
        } finally {
            leave(ip);
            if (!handedOver) closeQuietly(c);
        }
    }

    /** Method and path, headers lower-cased into h; null at end of stream. */
    private static String[] readRequest(InputStream in, Map<String, String> h, long deadline) throws IOException {
        String line = readLine(in, deadline);
        if (line == null) return null;
        String[] parts = line.split(" ");
        if (parts.length < 3) throw new IOException("bad request line");
        int total = line.length();
        while (true) {
            String l = readLine(in, deadline);
            if (l == null) throw new IOException("headers cut off");
            if (l.isEmpty()) break;
            total += l.length();
            if (total > HEADER_MAX) throw new IOException("headers too long");
            int colon = l.indexOf(':');
            if (colon > 0) h.put(l.substring(0, colon).trim().toLowerCase(Locale.ROOT), l.substring(colon + 1).trim());
        }
        return parts;
    }

    private static String readLine(InputStream in, long deadline) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream(128);
        while (true) {
            if (System.currentTimeMillis() > deadline) throw new SocketTimeoutException("deadline");
            int c = in.read();
            if (c < 0) return b.size() == 0 ? null : b.toString("UTF-8");
            if (c == '\n') break;
            if (c != '\r') b.write(c);
            if (b.size() > HEADER_MAX) throw new IOException("line too long");
        }
        return b.toString("UTF-8");
    }

    private static void respond(OutputStream out, int status, String type, byte[] body) throws IOException {
        String reason = status == 200 ? "OK" : status == 404 ? "Not Found" : "Error";
        String head = "HTTP/1.1 " + status + " " + reason + "\r\n"
            + "Content-Type: " + type + "\r\n"
            + "Content-Length: " + body.length + "\r\n"
            + "Cache-Control: no-cache\r\n"
            + "Connection: close\r\n"
            + "X-Content-Type-Options: nosniff\r\n"
            // Another site must not lay this page under its own and catch clicks for the desktop
            + "X-Frame-Options: DENY\r\n"
            + "Referrer-Policy: no-referrer\r\n"
            + "\r\n";
        out.write(head.getBytes(StandardCharsets.US_ASCII));
        out.write(body);
        out.flush();
    }

    private byte[] asset(String name) {
        AssetManager a = context.getAssets();
        try (InputStream in = a.open("web/" + name)) {
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
            return b.toByteArray();
        } catch (IOException e) {
            return null;
        }
    }

    /**
     * For "Add to Home Screen": xdesx's launcher icon with a green globe badge, so the web display does not look like
     * the app itself on a device that has both.
     */
    private synchronized byte[] icon() {
        if (iconPng != null) return iconPng;
        try {
            Drawable d = context.getPackageManager().getApplicationIcon(context.getPackageName());
            Bitmap b = Bitmap.createBitmap(192, 192, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(b);
            d.setBounds(0, 0, 192, 192);
            d.draw(c);
            // Badge at the lower right, inside the corner that home screens round off
            float cx = 138, cy = 138, r = 40;
            android.graphics.Paint p = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
            p.setColor(Style.BACKGROUND);
            c.drawCircle(cx, cy, r + 6, p);
            p.setColor(Style.OK);
            c.drawCircle(cx, cy, r, p);
            // The globe: outline, a meridian, the equator and two parallels
            p.setStyle(android.graphics.Paint.Style.STROKE);
            p.setStrokeWidth(4.5f);
            p.setColor(0xFFFFFFFF);
            float g = r * 0.62f;
            c.drawCircle(cx, cy, g, p);
            c.drawOval(new android.graphics.RectF(cx - g * 0.45f, cy - g, cx + g * 0.45f, cy + g), p);
            c.drawLine(cx - g, cy, cx + g, cy, p);
            float py = g * 0.5f, px = (float) Math.sqrt(g * g - py * py);
            c.drawLine(cx - px, cy - py, cx + px, cy - py, p);
            c.drawLine(cx - px, cy + py, cx + px, cy + py, p);
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            b.compress(Bitmap.CompressFormat.PNG, 100, o);
            iconPng = o.toByteArray();
        } catch (Exception e) {
            iconPng = new byte[0];
        }
        return iconPng;
    }

    // --- WebSocket ---

    /** Returns true when the socket now belongs to WirelessDisplay. */
    private boolean webSocket(Socket c, String ip, InputStream in, OutputStream out, Map<String, String> h) throws IOException {
        String key = h.get("sec-websocket-key");
        if (key == null) return false;
        // Another web page in the same browser must not reach the phone
        if (!WebAddress.asks(h.get("host"), h.get("origin"), c.getLocalAddress())) {
            respond(out, 403, "text/plain", "origin".getBytes(StandardCharsets.UTF_8));
            return false;
        }
        String accept;
        try {
            accept = Base64.encodeToString(MessageDigest.getInstance("SHA-1")
                .digest((key + WS_GUID).getBytes(StandardCharsets.US_ASCII)), Base64.NO_WRAP);
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        out.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            + "Sec-WebSocket-Accept: " + accept + "\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
        out.flush();
        WebSocket ws = new WebSocket(in, out);
        // The hello is small and comes within its time, whatever else arrives
        ws.setMaxMessage(SMALL_MESSAGE);
        ws.setDeadline(c, System.currentTimeMillis() + HELLO_MS);
        try {
            JSONObject hello = new JSONObject(ws.read().text());
            String id = hello.optString("id", "");
            String name = hello.optString("name", "").trim();
            if (name.isEmpty() || name.length() > 60) name = "Browser";
            String label = name + " (" + ip + ")";
            int w = clampEven(hello.optInt("w", 1280)), hh = clampEven(hello.optInt("h", 720));
            int[] size = WebAddress.fitPage(w, hh);
            // The page's device pixel ratio as a density for the picture it gets (DISPLAY.md §4.1); 0 from an older page
            double dpr = hello.optDouble("dpr", 0);
            int density = dpr >= 0.5 && dpr <= 4 ? (int) Math.round(160 * dpr * size[0] / w) : 0;
            WirelessDisplay wd = WirelessDisplay.get(context);
            if (!hello.optBoolean("retry")) wd.webReopened(id);
            // A reloaded page is here before its old connection has ended
            for (int i = 0; i < BUSY_WAITS && wd.isActive() && !wd.webResumable(id); i++) android.os.SystemClock.sleep(100);
            boolean busy = wd.isActive() && !wd.webResumable(id);
            Log.i(TAG, "hello from " + label + " " + w + "x" + hh + (hello.optBoolean("hidden") ? " hidden" : "")
                + (hello.optBoolean("retry") ? " again" : "") + (listener == null ? ": closed" : busy ? ": busy" : ": ok"));
            if (listener == null) {
                ws.sendText(status("closed"));
                ws.close();
                return false;
            }
            if (busy) {
                ws.sendText(status("busy"));
                ws.close();
                return false;
            }
            if (!id.matches("[0-9a-f]{32}")) {
                ws.sendText(status("version"));
                ws.close();
                return false;
            }
            ws.setDeadline(null, 0);
            ws.setMaxMessage(STREAM_MESSAGE);
            JSONObject ok = new JSONObject();
            ok.put("status", "ok");
            ok.put("view", !wd.webAllowed(id));
            ok.put("phone", phoneName());
            ok.put("version", appVersion());
            ok.put("w", size[0]);
            ok.put("h", size[1]);
            synchronized (wd) {
                if (wd.isActive() && !wd.webResumable(id)) {
                    ws.sendText(status("busy"));
                    ws.close();
                    return false;
                }
                // Sends ok itself, before any stream message; false when it may not start (see startWeb)
                if (!wd.startWeb(c, ws, id, context.getString(com.termux.x11.app.R.string.xd_web_receiver_name, label),
                        size[0], size[1], density, hello.optBoolean("hevc"), hello.optBoolean("rtc"), ok.toString())) {
                    ws.sendText(status("ended").replace("}", ",\"reason\":"
                        + JSONObject.quote(context.getString(com.termux.x11.app.R.string.xd_web_no_service)) + "}"));
                    ws.close();
                    return false;
                }
            }
            return true;
        } catch (JSONException e) {
            ws.close();
            return false;
        }
    }

    private static String status(String s) {
        return "{\"status\":\"" + s + "\"}";
    }

    private static int clampEven(int v) {
        return Math.max(320, Math.min(7680, v)) & ~1;
    }

    private String phoneName() {
        String n = Settings.Global.getString(context.getContentResolver(), "device_name");
        return n != null && !n.isEmpty() ? n : android.os.Build.MODEL;
    }

    private static void closeQuietly(Socket s) {
        try {
            s.close();
        } catch (IOException ignored) { }
    }
}
