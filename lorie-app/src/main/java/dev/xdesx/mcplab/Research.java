package dev.xdesx.mcplab;

import android.accessibilityservice.AccessibilityServiceInfo;
import android.app.UiAutomation;
import android.graphics.PixelFormat;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.net.Uri;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityWindowInfo;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// Android 17 development bridge. No screenshot encoder, coordinate injection, clipboard or IME.
public final class Research {
    private final String pkg, host;
    private String uid;
    private volatile PhoneLink phone;
    private int actions, epoch;
    private Process audio;
    private final boolean red;
    private boolean generic;
    private final Set<String> seen = new HashSet<>(), existing = new HashSet<>();
    private final HandlerThread worker = new HandlerThread("xdesx-research");
    private UiAutomation ui;
    private VirtualDisplay display;
    private int id;
    private String task;
    private CompactPage previous;

    private Research(String[] args) {
        pkg = PlatformPackage.resolve(args[0]);
        red = PlatformPackage.XHS.equals(pkg);
        host = args[1];
    }

    private static String exec(String... args) throws Exception {
        if (android.os.Build.VERSION.SDK_INT != 37) throw new IllegalStateException();
        Process p = new ProcessBuilder(args).redirectErrorStream(true).start();
        String result = new String(p.getInputStream().readAllBytes()).trim();
        if (p.waitFor() != 0) throw new IllegalStateException();
        return result;
    }

    private void mute() throws Exception {
        if (android.os.Build.VERSION.SDK_INT != 37) throw new IllegalStateException();
        String script;
        String paths = System.getenv("CLASSPATH");
        try (java.util.zip.ZipFile apk = new java.util.zip.ZipFile(paths.substring(paths.lastIndexOf(':') + 1))) {
            script = new String(apk.getInputStream(apk.getEntry("assets/ai/session.sh")).readAllBytes(),
                    java.nio.charset.StandardCharsets.UTF_8);
        }
        audio = new ProcessBuilder("sh", "-c", script, "xdesx-audio", pkg, "granted")
                .redirectError(ProcessBuilder.Redirect.INHERIT).start();
        uid = new BufferedReader(new InputStreamReader(audio.getInputStream())).readLine();
        if (uid == null || !uid.matches("[0-9]+")) throw new IllegalStateException();
    }

    private static final class InterruptedTask extends Exception {
        final String code;
        InterruptedTask(String code) { this.code = code; }
    }

    private void checkpoint(boolean refresh) throws Exception {
        int now = phone.status(actions, seen.size());
        if (now < 2 || now != epoch) {
            previous = null;
            epoch = now;
            if (now < 2 || !refresh) throw new InterruptedTask(now < 2 ? "PAUSED" : "STALE_VIEW");
        }
        if (audio != null && !audio.isAlive()) throw new IllegalStateException();
    }

    // Only the Android 17 shell worker uses this UiAutomation transport. Refuse an unavailable bridge.
    @android.annotation.SuppressLint({"PrivateApi", "SoonBlockedPrivateApi"})
    private void connect() throws Exception {
        Class<?> type = Class.forName("android.app.IUiAutomationConnection");
        Object bridge = Class.forName("android.app.UiAutomationConnection").getConstructor().newInstance();
        ui = UiAutomation.class.getConstructor(Looper.class, type).newInstance(worker.getLooper(), bridge);
        UiAutomation.class.getDeclaredMethod("connect", int.class)
                .invoke(ui, UiAutomation.FLAG_DONT_SUPPRESS_ACCESSIBILITY_SERVICES);
        AccessibilityServiceInfo info = ui.getServiceInfo();
        info.packageNames = new String[]{pkg};
        info.flags |= AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS
                | AccessibilityServiceInfo.FLAG_REPORT_VIEW_IDS | AccessibilityServiceInfo.FLAG_INCLUDE_NOT_IMPORTANT_VIEWS;
        info.eventTypes = AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED | AccessibilityEvent.TYPE_WINDOWS_CHANGED
                | AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED | AccessibilityEvent.TYPE_VIEW_SCROLLED;
        ui.setServiceInfo(info);
    }

    private void guard() throws Exception {
        String state = exec("sh", "-c", "dumpsys window | grep mTopFocusedDisplayId=; "
                + "dumpsys window policy | grep showing= | sed -n '1p'; "
                + "dumpsys power | grep mWakefulness= | sed -n '1p'");
        if (!state.replaceAll("[ \\t]", "").equals("mTopFocusedDisplayId=0\nshowing=false\nmWakefulness=Awake"))
            throw new IllegalStateException();
        if (!exec("sh", "-c", "pm list packages --user 0 -U " + pkg + " |grep -F 'package:" + pkg + " '")
                .equals("package:" + pkg + " uid:" + uid)) throw new IllegalStateException();
        for (String op : new String[]{"PLAY_AUDIO", "TAKE_AUDIO_FOCUS"}) {
            String mode = exec("cmd", "appops", "get", "--user", "0", pkg, op);
            if (mode.contains("\n") || !mode.split(";", 2)[0].equals(op + ": ignore"))
                throw new IllegalStateException();
        }
    }

    private String check() throws Exception {
        guard();
        if (!display.getDisplay().isValid() || id <= 0 || display.getDisplay().getDisplayId() != id)
            throw new IllegalStateException();
        String top = exec("sh", "-c", "dumpsys activity activities |awk '/^Display #/{d=$2} "
                + "/topResumedActivity=/{if(index($0,\" u0 " + pkg + "/\"))"
                + "for(i=1;i<NF;i++)if($i==\"u0\")print d,$(i+1),$(i+2)}'");
        String screen = generic ? "([.a-zA-Z0-9_$]+)" :
                "[.a-zA-Z0-9_]+[.](GlobalSearchActivity|SearchResultActivity|DetailFeedActivity|UltraDetailActivity)";
        Matcher m = Pattern.compile("#" + id + " " + Pattern.quote(pkg) + "/" + screen +
                " t([0-9]+)[}]?").matcher(top);
        if (!m.matches() || existing.contains(m.group(2))) throw new IllegalStateException();
        if (task == null) task = m.group(2);
        if (!task.equals(m.group(2))) throw new IllegalStateException();
        return m.group(1);
    }

    private CompactPage read(String activity) throws Exception {
        if (android.os.Build.VERSION.SDK_INT != 37) throw new IllegalStateException();
        ui.clearCache();
        List<AccessibilityWindowInfo> windows = ui.getWindowsOnAllDisplays().get(id);
        if (windows != null) for (AccessibilityWindowInfo window : windows) {
            if (window.getDisplayId() != id || !window.isFocused()
                    || window.getType() != AccessibilityWindowInfo.TYPE_APPLICATION) continue;
            AccessibilityNodeInfo root = window.getRoot();
            if (root != null && window.getId() == root.getWindowId() && pkg.equals(String.valueOf(root.getPackageName())))
                return new CompactPage(root, pkg, activity, seen, generic);
        }
        throw new IllegalStateException();
    }

    private void launch(String query) throws Exception {
        if ((!generic && query.isBlank()) || query.length() > 64 || query.matches("(?s).*\\p{Cntrl}.*")) throw new IllegalArgumentException();
        guard();
        String before = exec("sh", "-c", "dumpsys activity activities | grep -F ' u0 " + pkg + "/' | grep -oE ' t[0-9]+' | sort -u");
        for (String t : before.split("\\s+")) if (t.startsWith("t")) existing.add(t.substring(1));
        String status;
        if (generic) {
            // A singleTask launcher can move a user's existing task even with MULTIPLE_TASK.
            if (!existing.isEmpty()) {
                System.err.println("APP_ALREADY_OPEN");
                throw new IllegalStateException();
            }
            String resolved = exec("cmd", "package", "resolve-activity", "--brief", "--user", "0",
                    "-a", "android.intent.action.MAIN", "-c", "android.intent.category.LAUNCHER", "-p", pkg);
            String component = resolved.substring(resolved.lastIndexOf('\n') + 1).trim();
            if (!component.startsWith(pkg + "/")) throw new IllegalStateException();
            checkpoint(false);
            status = exec("am", "start", "--user", "0", "--display", Integer.toString(id),
                    "-f", "0x18800000", "-a", "android.intent.action.MAIN",
                    "-c", "android.intent.category.LAUNCHER", "-n", component);
        } else {
            String link = (red ? "xhsdiscover://search/result?keyword=" : "snssdk1128://search?keyword=") + Uri.encode(query);
            String entry = pkg + (red ? "/.routers.RouterPageActivity" : "/.app.DeepLinkHandlerActivity");
            checkpoint(false);
            status = exec("am", "start", "--user", "0", "--display", Integer.toString(id),
                    "-f", "0x18800000", "-a", "android.intent.action.VIEW", "-n", entry, "-d", link);
        }
        if (!status.startsWith("Starting:") || status.contains("Warning") || status.contains("Error"))
            throw new IllegalStateException();
        Thread.sleep(1950);
    }

    private JSONObject execute(JSONObject request) throws Exception {
        String op = request.getString("op");
        checkpoint(op.equals("observe") || op.equals("search"));
        if (op.equals("search") && actions == 0) launch(request.getString("query"));
        else if (!op.equals("observe")) {
            CompactPage old = previous;
            previous = null;
            if (old == null || !old.revision.equals(request.optString("rev")))
                return new JSONObject().put("error", "STALE_VIEW");
            String activity = check();
            CompactPage current = read(activity);
            if (!check().equals(activity)) throw new IllegalStateException();
            checkpoint(false);
            if (op.equals("back")) {
                // Fixed Back only after revalidating the focused virtual window.
                if (id <= 0 || !old.canGoBack(current))
                    return new JSONObject().put("error", "STALE_VIEW");
                exec("input", "-d", Integer.toString(id), "keyevent", "KEYCODE_BACK");
            } else if (!old.act(current, op, request.getInt("ref"), request.optString("text"))) {
                return new JSONObject().put("error", "STALE_VIEW");
            }
            Thread.sleep(op.equals("click") || op.equals("back") ? 950 : 370);
        }
        String activity = check();
        CompactPage fresh = read(activity);
        if (!check().equals(activity)) throw new IllegalStateException();
        actions++;
        checkpoint(false);
        fresh.commit(seen);
        checkpoint(false);
        previous = fresh;
        return previous.view;
    }

    @android.annotation.SuppressLint("SoonBlockedPrivateApi")
    private void disconnect() throws Exception {
        if (ui != null) UiAutomation.class.getDeclaredMethod("disconnect").invoke(ui);
    }

    private void run() throws Exception {
        Looper.prepareMainLooper();
        BufferedReader input = new BufferedReader(new InputStreamReader(System.in));
        String first = input.readLine();
        if (first == null || first.length() > 1024) return;
        JSONObject request = new JSONObject(first);
        if (!"search".equals(request.getString("op"))) return;
        // EOF during the consent dialog must revoke a pending request, even if nobody taps Deny.
        java.util.concurrent.ArrayBlockingQueue<String> commands = new java.util.concurrent.ArrayBlockingQueue<>(1);
        new Thread(() -> {
            try {
                String line;
                while ((line = input.readLine()) != null) {
                    if (line.isEmpty() || line.length() > 1024 || !commands.offer(line)) throw new IllegalStateException();
                }
                if (phone == null) System.exit(1);
                commands.put("");
            } catch (Exception disconnected) {
                System.exit(1);
            }
        }, "xdesx-mcp-stdin").start();
        try {
            String query = request.getString("query");
            generic = query.isEmpty();
            if (!generic && !PlatformPackage.hasSearch(pkg)) throw new IllegalArgumentException();
            phone = new PhoneLink(host, pkg, query);
        } catch (Exception denied) {
            System.err.println("PHONE_DENIED");
            throw denied;
        }
        worker.start();
        ImageReader sink = null;
        try {
            checkpoint(true);
            mute();
            guard();
            connect();
            sink = ImageReader.newInstance(900, 1800, PixelFormat.RGBA_8888, 3);
            sink.setOnImageAvailableListener(r -> {
                try (Image ignored = r.acquireLatestImage()) { /* drain without accessing pixels */ }
                catch (IllegalStateException closed) { /* session ended */ }
            }, new Handler(worker.getLooper()));
            display = IsolatedDisplay.create("Xdesx Window dev.xdesx.research/" + pkg,
                    900, 1800, 360, sink.getSurface());
            id = display.getDisplay().getDisplayId();
            for (int i = 0; i < 80; i++) {
                if (i != 0) {
                    String line = commands.take();
                    if (line.isEmpty()) break;
                    request = new JSONObject(line);
                    if ("search".equals(request.getString("op"))) throw new IllegalArgumentException();
                }
                try {
                    System.out.println(execute(request));
                } catch (InterruptedTask paused) {
                    if (task == null) throw paused;
                    System.out.println(new JSONObject().put("error", paused.code));
                }
                System.out.flush();
            }
        } finally {
            try {
                try { if (display != null) display.release(); }
                finally {
                    try { if (sink != null) sink.close(); }
                    finally { disconnect(); }
                }
            } finally {
                worker.quitSafely();
                if (audio != null) {
                    audio.getOutputStream().close();
                    if (audio.waitFor() != 0) throw new IllegalStateException();
                }
            }
        }
        phone.finish();
    }

    public static void main(String[] args) {
        try {
            if (android.os.Build.VERSION.SDK_INT != 37 || android.os.Process.myUid() != 2000)
                throw new IllegalStateException();
            new Research(args).run();
            System.exit(0);
        } catch (Exception | LinkageError error) {
            System.err.println("RESEARCH_STOPPED " + error.getClass().getSimpleName());
            System.exit(1);
        }
    }
}
