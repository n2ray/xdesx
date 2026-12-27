// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.accessibilityservice.AccessibilityServiceInfo;
import android.app.UiAutomation;
import android.graphics.Bitmap;
import android.graphics.PixelFormat;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.text.InputType;
import android.view.Display;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction;
import android.view.accessibility.AccessibilityWindowInfo;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;

/** One app on one muted screen that nobody sees and that never takes the focus. A process of its own: when it ends for
 *  any reason its screen goes with it, and the sound guard, whose stdin it holds, gives the app its sound back. */
@androidx.annotation.RequiresApi(34)
public final class OpenWorker {
    /** Ends the session, the code goes to the client. */
    private static final class Fault extends Exception {
        Fault(String code) { super(code); }
    }

    private final String app, pkg, user;
    private final HandlerThread thread = new HandlerThread("xdesx-worker");
    private final AppPage.Refs refs = new AppPage.Refs();
    private InputInjector injector;
    private UiAutomation ui;
    private VirtualDisplay display;
    private ImageReader sink;
    private Image frame;
    private int id;
    private boolean taken;
    private final java.util.Set<Integer> ours = new java.util.HashSet<>();
    private String how = "closed";
    private AppPage last;
    private java.lang.Process sound;

    private OpenWorker(String app) {
        this.app = app;
        pkg = TaskMover.packageOf(app);
        user = "" + TaskMover.userOf(app);
    }

    private static String exec(String... args) { return InjectorService.exec(10_000, args)[1].trim(); }

    private void mute() throws Exception {
        sound = OpenInterface.guard("start", app).start();
        BufferedReader out = new BufferedReader(new InputStreamReader(sound.getInputStream()));
        String line = out.readLine();
        if (!"MUTED".equals(line)) throw new Fault(line == null || !line.matches("[A-Z_]+") ? "SOUND_FAILED" : line);
    }

    /** @param how "shown" when the user has the app now, which may go on playing */
    private boolean unmute(String how) throws Exception {
        if (sound == null) return true;
        try (OutputStream in = sound.getOutputStream()) { in.write((how + "\n").getBytes()); }
        catch (java.io.IOException ended) { /* its exit code says how */ }
        return sound.waitFor() == 0;
    }

    @android.annotation.SuppressLint({"PrivateApi", "SoonBlockedPrivateApi"})
    private void connect() throws Exception {
        Class<?> type = Class.forName("android.app.IUiAutomationConnection");
        Object bridge = Class.forName("android.app.UiAutomationConnection").getConstructor().newInstance();
        ui = UiAutomation.class.getConstructor(Looper.class, type).newInstance(thread.getLooper(), bridge);
        UiAutomation.class.getDeclaredMethod("connect", int.class)
                .invoke(ui, UiAutomation.FLAG_DONT_SUPPRESS_ACCESSIBILITY_SERVICES);
        AccessibilityServiceInfo info = ui.getServiceInfo();
        // Events only of this app: what the user does meanwhile must not keep settle() waiting.
        info.packageNames = new String[]{pkg};
        info.flags |= AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS
                | AccessibilityServiceInfo.FLAG_REPORT_VIEW_IDS | AccessibilityServiceInfo.FLAG_INCLUDE_NOT_IMPORTANT_VIEWS;
        info.eventTypes = AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED | AccessibilityEvent.TYPE_WINDOWS_CHANGED
                | AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED | AccessibilityEvent.TYPE_VIEW_SCROLLED;
        ui.setServiceInfo(info);
    }

    // ---- tasks

    private static final class Task {
        int task, display;
        boolean visible;
    }

    /** This app's tasks, the one used last first. Not those of its dual app. */
    private List<Task> tasks() throws Exception {
        List<Task> found = new java.util.ArrayList<>();
        for (Object info : TaskMover.allRoots(TaskMover.taskManager())) {
            Class<?> c = info.getClass();
            // belongsTo: a closed app can leave its task behind without an activity
            if (!TaskMover.hasBasePackage(info, pkg) || !TaskMover.belongsTo(info, pkg) || c.getField("userId").getInt(info) != TaskMover.userOf(app)) continue;
            Task t = new Task();
            t.task = c.getField("taskId").getInt(info);
            t.display = c.getField("displayId").getInt(info);
            t.visible = TaskMover.visible(info);
            found.add(t);
        }
        return found;
    }

    /** The app's task to go on with, null for a new one. Never one the user is looking at. */
    private Task open() throws Exception {
        Task best = null;
        for (Task t : tasks()) {
            if (t.display == Display.DEFAULT_DISPLAY) {
                if (t.visible) throw new Fault("APP_IN_USE");
                if (best == null) best = t;
            } else {
                // A window on the xdesx desktop may be taken back unless the user is working in it.
                Display on = AppDisplay.manager().getDisplay(t.display);
                if (on == null || !on.getName().startsWith(AppDisplay.WINDOW_PREFIX) || TaskMover.focusedDisplay() == t.display)
                    throw new Fault("APP_IN_USE");
                // Only one can be taken, and the sound of the other would go too
                if (best != null && best.display != Display.DEFAULT_DISPLAY) throw new Fault("APP_IN_USE");
                best = t;
            }
        }
        return best;
    }

    /** The user opened the app: it left for another screen, or they have a window of their own. It is theirs from then
     *  on, with its sound, as after "show". The hidden screen's old windows would still lead into it. */
    private void checkOurs() throws Exception {
        for (Task t : tasks()) {
            if (t.display == id) ours.add(t.task);
            else if (t.visible || ours.contains(t.task)) {
                how = "shown";
                throw new Fault("TAKEN_BY_USER");
            }
        }
    }

    private void launch(Task old, String url, JSONObject give) throws Exception {
        if (old != null) {
            TaskMover.moveTo(TaskMover.taskManager(), old.task, id);
            if (old.display != Display.DEFAULT_DISPLAY) taken = true;
        }
        if (old == null || !url.isEmpty() || give != null) {
            List<String> am = new java.util.ArrayList<>(List.of("am", "start", "--user", user, "--display", "" + id));
            // HyperOS asks which one is meant when an app has a dual app, whatever --user says. This tells it that is settled.
            if (give != null || !url.isEmpty()) am.addAll(List.of("--ez", "android.intent.extra.xspace_userid_selected", "true"));
            // NEW_TASK and EXCLUDE_FROM_RECENTS, and MULTIPLE_TASK when there is no task to go on with
            am.addAll(List.of("-f", old == null ? "0x18800000" : "0x10800000"));
            if (give != null) {
                boolean send = give.getString("action").equals("android.intent.action.SEND");
                am.addAll(List.of("-a", give.getString("action"), "-t", give.getString("type"), "-n", give.getString("component")));
                am.addAll(send ? List.of("--eu", "android.intent.extra.STREAM", give.getString("uri")) : List.of("-d", give.getString("uri")));
            } else if (url.isEmpty()) {
                String found = exec("cmd", "package", "resolve-activity", "--brief", "--user", user,
                        "-a", "android.intent.action.MAIN", "-c", "android.intent.category.LAUNCHER", "-p", pkg);
                String component = found.substring(found.lastIndexOf('\n') + 1).trim();
                if (!component.startsWith(pkg + "/")) throw new Fault("CANNOT_OPEN");
                am.addAll(List.of("-a", "android.intent.action.MAIN", "-c", "android.intent.category.LAUNCHER", "-n", component));
            } else am.addAll(List.of("-a", "android.intent.action.VIEW", "-d", url, "-p", pkg));
            if (exec(am.toArray(new String[0])).contains("Error")) throw new Fault(give != null ? "CANNOT_OPEN_FILE" : url.isEmpty() ? "CANNOT_OPEN" : "CANNOT_OPEN_URL");
        }
        // The first window is often a splash screen. Go on once there is something to read.
        for (long end = SystemClock.uptimeMillis() + 10000; ; ) {
            settle();
            AccessibilityNodeInfo root = root();
            if (root != null && (!pkg.contentEquals(root.getPackageName()) || !new AppPage(root, new AppPage.Refs()).rows.isEmpty())) return;
            if (SystemClock.uptimeMillis() > end) {
                if (root == null) throw new Fault(noWindow());
                return; // drawn without controls, a game for example: an image still shows it
            }
        }
    }

    // ---- the page

    /** Waits until the page stands still after an action. */
    private void settle() throws Exception {
        Thread.sleep(200); // what the action starts, or waitForIdle would see the calm before it
        try { ui.waitForIdle(300, 2500); }
        catch (TimeoutException moving) { /* an animation or a video: read it as it is */ }
    }

    private AccessibilityNodeInfo root() throws Exception {
        checkOurs();
        ui.clearCache();
        List<AccessibilityWindowInfo> windows = ui.getWindowsOnAllDisplays().get(id);
        AccessibilityNodeInfo top = null;
        if (windows != null) for (AccessibilityWindowInfo w : windows) {
            if (w.getType() != AccessibilityWindowInfo.TYPE_APPLICATION) continue;
            AccessibilityNodeInfo root = w.getRoot();
            if (root == null || root.getPackageName() == null) continue;
            if (w.isFocused()) return root;
            if (top == null) top = root;
        }
        return top;
    }

    private static JSONObject error(String code) throws Exception { return new JSONObject().put("error", code); }

    /** Some systems put every screen to sleep with the phone's, Android 17 on the emulator for one. The app waits there.
     *  HyperOS leaves this one on, and freezes the app on it. */
    private String noWindow() throws Exception {
        return display.getDisplay().getState() == Display.STATE_OFF
                || AppDisplay.manager().getDisplay(Display.DEFAULT_DISPLAY).getState() != Display.STATE_ON ? "SCREEN_OFF" : "NO_WINDOW";
    }

    private JSONObject see(boolean all) throws Exception {
        if (!sound.isAlive()) throw new Fault("SOUND_FAILED");
        AccessibilityNodeInfo root = root();
        if (root == null) {
            if (tasks().stream().noneMatch(t -> t.display == id)) throw new Fault("APP_CLOSED");
            return error(noWindow());
        }
        // Another app or a system dialog in front. Its content is not the agent's to read, "back" leaves it.
        if (!pkg.contentEquals(root.getPackageName())) {
            last = null;
            return error("OTHER_APP").put("app", root.getPackageName().toString());
        }
        AppPage page = new AppPage(root, refs);
        JSONObject view = page.view(all ? null : last);
        last = page;
        return view;
    }

    private void key(int code) throws Exception {
        long now = SystemClock.uptimeMillis();
        for (int action = 0; action < 2; action++)
            injector.send(new KeyEvent(now, now + action, action, code, 0, 0, -1, 0, 0, InputDevice.SOURCE_KEYBOARD), id);
    }

    private void touch(long down, int action, float x, float y, int pause) throws Exception {
        MotionEvent e = MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, x, y, 0);
        e.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        injector.send(e, id);
        e.recycle();
        Thread.sleep(pause);
    }

    /** One finger: a tap at a single point, a drag along several. Null when done, or why not. */
    private String touch(JSONArray points, boolean hold) throws Exception {
        if (points.length() > 50) return "TOO_MANY_POINTS"; // 10 s, the client waits for 40
        for (int i = 0; i < points.length(); i++) {
            int x = points.getJSONArray(i).getInt(0), y = points.getJSONArray(i).getInt(1);
            if (x < 0 || y < 0 || x >= sink.getWidth() || y >= sink.getHeight()) return "OUTSIDE";
        }
        long down = SystemClock.uptimeMillis();
        float x = points.getJSONArray(0).getInt(0), y = points.getJSONArray(0).getInt(1);
        touch(down, MotionEvent.ACTION_DOWN, x, y, hold ? 1000 : 50); // longer than Android's own long press
        for (int i = 1; i < points.length(); i++) {
            float dx = (points.getJSONArray(i).getInt(0) - x) / 20, dy = (points.getJSONArray(i).getInt(1) - y) / 20;
            for (int step = 0; step < 20; step++) touch(down, MotionEvent.ACTION_MOVE, x += dx, y += dy, 10);
        }
        if (points.length() > 1) Thread.sleep(100); // let go at rest, or a list or map flies on
        touch(down, MotionEvent.ACTION_UP, x, y, 50);
        return null;
    }

    private static int keyCode(String name) {
        switch (name) {
            case "enter": return KeyEvent.KEYCODE_ENTER;
            case "tab": return KeyEvent.KEYCODE_TAB;
            case "escape": return KeyEvent.KEYCODE_ESCAPE;
            case "delete": return KeyEvent.KEYCODE_DEL;
            case "up": return KeyEvent.KEYCODE_DPAD_UP;
            case "down": return KeyEvent.KEYCODE_DPAD_DOWN;
            case "left": return KeyEvent.KEYCODE_DPAD_LEFT;
            case "right": return KeyEvent.KEYCODE_DPAD_RIGHT;
            default: return KeyEvent.KEYCODE_UNKNOWN;
        }
    }

    /** Null when done, or why not. */
    private String act(String op, JSONObject in) throws Exception {
        AccessibilityNodeInfo root = root();
        boolean hold = in.optBoolean("hold");
        if (root == null && noWindow().equals("SCREEN_OFF")) return "SCREEN_OFF"; // a key would wait there for the app
        if (op.equals("back")) { key(KeyEvent.KEYCODE_BACK); return null; }
        if (root == null || !pkg.contentEquals(root.getPackageName())) return "PAGE_CHANGED";
        if (op.equals("key")) {
            int code = keyCode(in.optString("key"));
            if (code == KeyEvent.KEYCODE_UNKNOWN) return "UNKNOWN_KEY";
            AccessibilityNodeInfo field = root.findFocus(AccessibilityNodeInfo.FOCUS_INPUT);
            // The keyboard's own Search or Send key. In a field of one line Android tells the app which of them it is only
            // with a real Enter. In one of several lines, or one it says nothing about, that would be a line break.
            int type = field == null ? 0 : field.getInputType();
            boolean line = type != 0 && !field.isMultiLine() && (type & (InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_IME_MULTI_LINE)) == 0;
            if (code == KeyEvent.KEYCODE_ENTER && field != null && !line && field.getActionList().contains(AccessibilityAction.ACTION_IME_ENTER)
                    && field.performAction(AccessibilityAction.ACTION_IME_ENTER.getId())) return null;
            key(code);
            return null;
        }
        if (in.has("points")) return touch(in.getJSONArray("points"), hold);
        AppPage now = new AppPage(root, refs);
        AppPage.Row row;
        if (in.has("ref")) {
            AppPage.Row old = last == null || last.window != now.window ? null : last.rows.get(in.getInt("ref"));
            row = now.rows.get(in.getInt("ref"));
            if (old == null || !old.still(row)) return "PAGE_CHANGED";
        } else if ((row = now.list()) == null) return "NOTHING_TO_SCROLL";
        String need = hold ? "hold" : op;
        if (!row.does.contains(need)) return "CANNOT_" + need.toUpperCase(java.util.Locale.ROOT);
        if (op.equals("type")) {
            Bundle args = new Bundle();
            args.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, in.getString("text"));
            row.node.performAction(AccessibilityNodeInfo.ACTION_FOCUS);
            return row.node.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args) ? null : "REFUSED";
        }
        boolean done = row.node.performAction(hold ? AccessibilityNodeInfo.ACTION_LONG_CLICK : op.equals("click") ? AccessibilityNodeInfo.ACTION_CLICK
                : in.optBoolean("prev") ? AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD : AccessibilityNodeInfo.ACTION_SCROLL_FORWARD);
        if (done) return null;
        if (op.equals("scroll")) return "END";
        // Some buttons only listen for a finger
        int[] at = now.middle(row);
        return at == null ? "REFUSED" : touch(new JSONArray().put(new JSONArray(at)), hold);
    }

    private synchronized String image() throws Exception {
        if (frame == null) return null;
        Image.Plane plane = frame.getPlanes()[0];
        int stride = plane.getRowStride() / plane.getPixelStride();
        Bitmap all = Bitmap.createBitmap(stride, frame.getHeight(), Bitmap.Config.ARGB_8888);
        all.copyPixelsFromBuffer(plane.getBuffer().rewind());
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        Bitmap.createBitmap(all, 0, 0, frame.getWidth(), frame.getHeight()).compress(Bitmap.CompressFormat.JPEG, 80, out);
        return android.util.Base64.encodeToString(out.toByteArray(), android.util.Base64.NO_WRAP);
    }

    /** Keeps the last frame: a page that stands still draws no other. */
    private synchronized void drawn(ImageReader from) {
        try {
            Image next = from.acquireLatestImage();
            if (next == null) return;
            if (frame != null) frame.close();
            frame = next;
        } catch (IllegalStateException closed) { /* the session ended */ }
    }

    /** Until one of the words is on the page. False when none came, or another app is in front. */
    private boolean await(JSONArray words) throws Exception {
        for (long end = SystemClock.uptimeMillis() + 15000; ; Thread.sleep(300)) {
            AccessibilityNodeInfo root = root();
            if (root != null) {
                if (!pkg.contentEquals(root.getPackageName())) return false;
                if (new AppPage(root, new AppPage.Refs()).shows(words)) { settle(); return true; }
            }
            if (SystemClock.uptimeMillis() > end) return false;
        }
    }

    private JSONObject execute(JSONObject in) throws Exception {
        String op = in.getString("op");
        boolean look = op.equals("see");
        String refused = look || op.equals("open") ? null : act(op, in);
        if (!look) settle();
        JSONArray words = in.optJSONArray("wait");
        if (refused == null && words != null && !await(words)) refused = "TEXT_NOT_SEEN";
        JSONObject view = see(in.optBoolean("all"));
        if (refused != null && !view.has("error")) view.put("error", refused);
        if (in.optBoolean("image") && !"SCREEN_OFF".equals(view.optString("error"))) { // that picture would be an old one
            String jpeg = image();
            if (jpeg != null) view.put("jpeg", jpeg);
        }
        return view;
    }

    @android.annotation.SuppressLint("SoonBlockedPrivateApi")
    private void run(int width, int height, int dpi) throws Exception {
        BufferedReader in = new BufferedReader(new InputStreamReader(System.in));
        JSONObject request = new JSONObject(in.readLine());
        try {
            injector = new InputInjector(null);
            Task old = open();
            mute();
            thread.start();
            connect();
            sink = ImageReader.newInstance(width, height, PixelFormat.RGBA_8888, 3);
            sink.setOnImageAvailableListener(this::drawn, new Handler(thread.getLooper()));
            display = AppDisplay.create(AppDisplay.AGENT_PREFIX + app, width, height, dpi, sink.getSurface(), 0);
            id = display.getDisplay().getDisplayId();
            if (!AppDisplay.leavesFocus(display.getDisplay())) throw new Fault("NO_SCREEN"); // a phone that ignores the flags
            // As on the desktop's own windows, so that a later move there changes nothing for the app.
            AppDisplay.followWindowOrientation(id);
            launch(old, request.optString("url"), request.optJSONObject("give"));
            JSONObject first = execute(request).put("display", id);
            if (taken) first.put("taken", true);
            System.out.println(first);
            LinkedBlockingQueue<String> lines = new LinkedBlockingQueue<>();
            Thread reader = new Thread(() -> {
                try { for (String line; (line = in.readLine()) != null; ) lines.add(line); }
                catch (java.io.IOException gone) { /* as its end */ }
                lines.add("");
            }, "xdesx-requests");
            reader.setDaemon(true);
            reader.start();
            for (String line; !"".equals(line = lines.poll(500, TimeUnit.MILLISECONDS)); ) {
                if (line == null) { checkOurs(); continue; }
                request = new JSONObject(line);
                if (request.getString("op").equals("shown")) { how = "shown"; break; }
                System.out.println(execute(request));
            }
        } finally {
            // Shown: the app is the user's already, only an empty screen is left here.
            boolean quiet = !how.equals("shown") || unmute(how);
            if (display != null) display.release();
            if (ui != null) UiAutomation.class.getDeclaredMethod("disconnect").invoke(ui);
            if (!how.equals("shown")) quiet = unmute(how);
            System.err.println(quiet ? "RESTORED" : "SOUND_NOT_RESTORED");
        }
    }

    public static void main(String[] args) {
        int code = 1;
        try {
            Looper.prepareMainLooper();
            new OpenWorker(args[0]).run(Integer.parseInt(args[1]), Integer.parseInt(args[2]), Integer.parseInt(args[3]));
            code = 0;
        } catch (Fault fault) {
            System.err.println("FAULT " + fault.getMessage());
        } catch (Exception | LinkageError failure) {
            // Class names and lines only: a message can quote the page
            System.err.println("FAULT WORKER_FAILED");
            StackTraceElement[] at = failure.getStackTrace();
            android.util.Log.w("XdesxOpen", failure.getClass().getName() + (at.length > 0 ? " at " + at[0] : ""));
        }
        System.exit(code);
    }
}
