package com.termux.x11;

import android.content.Intent;

import android.hardware.display.VirtualDisplay;
import android.os.Binder;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.SystemClock;
import android.util.Log;
import android.view.MotionEvent;
import android.view.Surface;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.util.ArrayDeque;
import java.util.HashMap;
import java.util.HashSet;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/**
 * One session of the injector, as the shell user (uid 2000), which may inject input into other apps and read /dev/input.
 * Normal apps have neither. There are two hosts:
 * - As a Shizuku user service, this is a whole process of this APK's code. It dies with the app (daemon(false) and the
 *   link-to-death below) and every grab ends with the process, so a crash cannot take the keyboard away for good.
 * - In ShellServer, the process stays because starting it again may need Wi-Fi. So everything a session holds is given
 *   back here when the session ends, and only xdesx's uid may call.
 *
 * All input from all threads goes through one worker, in order, because InputInjector sleeps between button changes.
 */
public class InjectorService extends IInjector.Stub {
    private static final String TAG = "XdesxInjector";
    private static final int NO_UID = -1;
    private static final String OVER = ShellText.code(ShellText.SESSION_OVER);
    private static final long AM_TIMEOUT_MS = 10000, DUMPSYS_TIMEOUT_MS = 5000, SHUTDOWN_TIMEOUT_MS = 2000;
    /** Time for a focus change to reach the input system before a key is sent. */
    private static final int FOCUS_SETTLE_MS = 60;
    /** 2 felt right for a physical mouse on a 2560 wide display. */
    private static final float MOUSE_GAIN = 2f, MOUSE_REFERENCE_WIDTH = 2560f;
    /** The touchpad's gain was tuned on a 1920 wide desktop. */
    private static final float PAD_REFERENCE_WIDTH = 1920f;
    private static final float WHEEL_STEP = 1f;
    private static final long KEY_REPEAT_DELAY_MS = 400, KEY_REPEAT_MS = 40;
    private static final long SESSION_POLL_MS = 1000;
    /** How long one drain runs before the worker may take a timer (key repeat, a swipe's end) in between. */
    private static final long DRAIN_MS = 8;
    private static final int BTN_LEFT = 272, BTN_RIGHT = 273, BTN_MIDDLE = 274, BTN_SIDE = 275, BTN_EXTRA = 276,
        BTN_FORWARD = 277, BTN_BACK = 278;

    private interface Task {
        void run() throws Exception;
    }

    private final ScheduledExecutorService worker = Executors.newSingleThreadScheduledExecutor();
    /** Tasks in the order they came, run by one drain on the worker: a burst of moves or wheel ticks is one task. */
    private final ArrayDeque<Task> pending = new ArrayDeque<>();
    private boolean draining;
    private final InputInjector injector;
    private final String injectorError;
    private EvdevReader reader;
    private volatile IInjectorListener listener;
    private volatile float mouseSpeed = 1f;
    /** The phone was touched since the external display last had focus. */
    private volatile boolean focusStale;
    private volatile boolean hotkeyAllowed = true;
    /** Game passthrough (GAMING.md): the keys and mouse are the app's own, nothing grabbed, the external display focused. */
    private volatile boolean gameMode;
    /** Counts key presses, so a timer from an earlier press of the same key stops. */
    private int repeatPress;
    private final AudioRouter audio = new AudioRouter();
    private final DensityOverride density = new DensityOverride();
    private final PanelFit panels = new PanelFit();
    private final ImePlacement imes = new ImePlacement();
    /** All three on the worker: the browser's layout (null without one), whether input is taken over, and the keyboard for that. */
    private String webLayout;
    private boolean takenOver;
    private UhidKeyboard webKeyboard;
    /** The on-screen gamepad (GAMEPAD.md), made on first use and closed with the session. */
    private final GamepadHid gamepad = new GamepadHid();
    private final OutputCapture output = new OutputCapture();
    private volatile boolean enabled = true, watchSession, inSession;
    private volatile String packageName;
    private volatile int displayId = -1;
    /** The pointer over apps, drawn here when xdesx asks (pointerLayer); moved with every place the injector makes. */
    private final PointerLayer pointer = new PointerLayer();
    /** The privacy cover's mute of the external screen's apps; whatever a crash left silenced goes back at once. */
    private final CoverMute coverMute = new CoverMute();
    { new Thread(coverMute::restore, "xdesk-cover-restore").start(); }
    private Thread sessionWatcher;
    private String ownPackage;
    private boolean linked;
    private volatile boolean sessionOver;
    /** Said once per session that the system refuses injection, see refused. */
    private volatile boolean toldInjectionRefused;
    private final int onlyUid;
    /** Displays this session made for apps, by id, see AppDisplay. They end with the session. */
    private final HashMap<Integer, VirtualDisplay> appDisplays = new HashMap<>();
    // Guarded by appDisplays. Login lifetime and current keyboard focus are independent.
    private final HashSet<Integer> macLoginEditors = new HashSet<>();

    private static final int BACK_CHECK_MS = 800;
    private final boolean[] sideButtonIsKey = new boolean[2];

    /**
     * RustDesk in a session keeps the mouse's side buttons as they always went, because they belong to the remote machine.
     * Elsewhere a side button is Back or Forward: as a mouse button it would only act as a press at the cursor, because
     * Android turns these into keys for a real mouse but not for an injected one.
     */
    private boolean sideButtonsAreKeys() {
        boolean remote = AppInputProfile.forPackage(packageName).hoverButtons && (inSession || !watchSession);
        return !remote;
    }

    /** Back on an app's top screen can close it or uncover something else, so look at what is in front afterwards. */
    private void checkTopAfterBack(int keyCode) {
        if (keyCode != android.view.KeyEvent.KEYCODE_BACK) return;
        worker.schedule(() -> post(() -> {
            String own = ownPackage;
            if (own == null) return;
            String top = TaskMover.topPackage(injector.displayId(), own);
            IInjectorListener l = listener;
            if (top != null && l != null) l.onTopApp(top);
        }), BACK_CHECK_MS, TimeUnit.MILLISECONDS);
    }

    /** The web keyboard exists while a browser is here and input is taken over. On the worker. */
    private void updateWebKeyboard() {
        String wanted = takenOver ? webLayout : null;
        if (webKeyboard != null && !webKeyboard.layout().equals(wanted)) {
            webKeyboard.close();
            webKeyboard = null;
        }
        if (wanted != null && webKeyboard == null) webKeyboard = UhidKeyboard.create(wanted);
    }

    private void closeWebKeyboard() {
        if (webKeyboard != null) webKeyboard.close();
        webKeyboard = null;
    }

    private final EvdevReader.Sink physical = new EvdevReader.Sink() {
        @Override public void onForwarding(final boolean on, final int devices) {
            post(() -> {
                takenOver = on;
                updateWebKeyboard();
                if (on) {
                    injector.take();
                    focusStale = false;
                    // Candidates for the physical keyboard next to the text, not on the phone
                    if (webKeyboard != null || ImePlacement.hasPhysicalKeyboard()) imes.place(injector.displayId(), true);
                } else {
                    injector.releaseAll();
                    injector.hoverExit();
                    imes.place(injector.displayId(), false);
                }
                IInjectorListener l = listener;
                if (l != null) l.onForwarding(on, devices);
            });
        }
        @Override public void onDeviceCount(final int devices, final boolean removed) {
            post(() -> {
                // A key or button held on a device that went away would stay down for ever
                if (removed) injector.releaseAll();
                IInjectorListener l = listener;
                if (l != null) l.onForwarding(true, devices);
            });
        }
        @Override public void onModifiersUp() {
            post(injector::clearModifiers);
        }
        @Override public void onMove(final int dx, final int dy) {
            post(new MoveTask(true, dx, dy));
        }
        @Override public void onWheel(final int vertical, final int horizontal) {
            postScroll(vertical * WHEEL_STEP, horizontal * WHEEL_STEP);
        }
        @Override public void onButton(int evdevCode, final boolean down) {
            // Mice name their side buttons either way: BTN_BACK and BTN_FORWARD are BTN_SIDE and BTN_EXTRA here
            final int code = evdevCode == BTN_BACK ? BTN_SIDE : evdevCode == BTN_FORWARD ? BTN_EXTRA : evdevCode;
            if (code == BTN_SIDE || code == BTN_EXTRA) {
                int side = code == BTN_SIDE ? 0 : 1;
                // Decided on the press, so a press and its release always go the same way
                if (down) sideButtonIsKey[side] = sideButtonsAreKeys();
                if (sideButtonIsKey[side]) {
                    if (!down) return;
                    final int keyCode = code == BTN_SIDE ? android.view.KeyEvent.KEYCODE_BACK : android.view.KeyEvent.KEYCODE_FORWARD;
                    post(() -> {
                        injector.focus(injector.displayId());
                        Thread.sleep(FOCUS_SETTLE_MS);
                        focusStale = false;
                        injector.androidKey(keyCode);
                        checkTopAfterBack(keyCode);
                    });
                    return;
                }
            }
            post(() -> {
                int bit = androidButton(code);
                if (bit != 0) injector.button(bit, down);
                if (!down) notifyButtonUp();
            });
        }
        @Override public void onKey(final int code, final int value) {
            post(() -> {
                if (focusStale) {
                    injector.focus(injector.displayId());
                    Thread.sleep(FOCUS_SETTLE_MS);
                    focusStale = false;
                }
                injector.key(code, value);
                if (value == 1) startRepeat(code);
            });
        }
        @Override public void onGameKey() {
            game(!gameMode, true);
        }
        @Override public void onKeyboardUsed() {
            post(() -> {
                if (!focusStale) return;
                injector.focus(injector.displayId());
                focusStale = false;
            });
        }
    };

    /** Started by name by Shizuku, which also decides who gets the Binder. */
    public InjectorService() {
        this(NO_UID);
    }

    /** @param onlyUid the only caller allowed, and the process outlives this session. See ShellServer. */
    InjectorService(int onlyUid) {
        this.onlyUid = onlyUid;
        // Grabs end with the process by themselves, the sound route does not
        Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((thread, e) -> {
            Log.e(TAG, "injector crashed", e);
            try {
                audio.clear(false);
                imes.restoreAll();
                density.clearOurs();
                panels.clearOurs();
            } finally {
                if (previous != null) previous.uncaughtException(thread, e);
                else System.exit(1);
            }
        });
        InputInjector i = null;
        String error = null;
        try {
            i = new InputInjector(new InputInjector.CursorListener() {
                @Override public void onCursor(int x, int y) {
                    pointer.moveTo(x, y);
                    IInjectorListener l = listener;
                    try {
                        if (l != null) l.onCursor(x, y);
                    } catch (RemoteException ignored) { }
                }
                @Override public void onFingers(float[] x, float[] y) {
                    IInjectorListener l = listener;
                    try {
                        if (l != null) l.onFingers(x, y);
                    } catch (RemoteException ignored) { }
                }
                @Override public void onEdgePush(int edge, int dx, int dy, boolean held, int x, int y, boolean left) {
                    IInjectorListener l = listener;
                    try {
                        if (l != null) l.onEdgePush(edge, dx, dy, held, x, y, left);
                    } catch (RemoteException ignored) { }
                }
            });
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.e(TAG, "no input injection", e);
            error = e.toString();
        }
        injector = i;
        injectorError = error;
    }

    /** IInjector.destroy: Shizuku itself calls it when it removes the service, so it is not xdesx's alone. */
    private static final int TRANSACTION_DESTROY = 16777114;
    // Shizuku supplies the Binder, but does not tell us the client UID at startup.
    private final InjectorCaller verifiedCaller = new InjectorCaller(BuildConfig.APPLICATION_ID, uid -> {
        long token = Binder.clearCallingIdentity();
        try {
            return AppDisplay.shellContext().getPackageManager().getPackagesForUid(uid);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            Log.w(TAG, "Cannot verify injector caller", e);
            return null;
        } finally {
            Binder.restoreCallingIdentity(token);
        }
    });

    @Override public boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        int caller = Binder.getCallingUid();
        if (onlyUid != NO_UID) {
            if (caller != onlyUid) throw new SecurityException("not xdesx");
        } else if (code != TRANSACTION_DESTROY && !verifiedCaller.accepts(caller)) {
            // Defence in depth: Shizuku decides who gets the Binder, but nothing else may use it either
            throw new SecurityException("not xdesx");
        }
        return super.onTransact(code, data, reply, flags);
    }

    private static int androidButton(int code) {
        switch (code) {
            case BTN_LEFT: return MotionEvent.BUTTON_PRIMARY;
            case BTN_RIGHT: return MotionEvent.BUTTON_SECONDARY;
            case BTN_MIDDLE: return MotionEvent.BUTTON_TERTIARY;
            case BTN_SIDE: return MotionEvent.BUTTON_BACK;
            case BTN_EXTRA: return MotionEvent.BUTTON_FORWARD;
            default: return 0;
        }
    }

    /** Input and other work of a session that is still on. */
    private void post(final Task t) {
        if (!sessionOver) enqueue(t);
    }

    /** injectInputEvent throws SecurityException when the system does not let the shell user inject, as MIUI does by default. */
    private static boolean refused(Exception e) {
        return e instanceof SecurityException || (e instanceof java.lang.reflect.InvocationTargetException && e.getCause() instanceof SecurityException);
    }

    /** A mouse move not yet injected. The phone's pad and a physical mouse use different gains, so only equal ones merge. */
    private final class MoveTask implements Task {
        final boolean physical;
        float dx, dy;

        MoveTask(boolean physical, float dx, float dy) {
            this.physical = physical;
            this.dx = dx;
            this.dy = dy;
        }

        @Override public void run() throws Exception {
            float gain = physical
                ? MOUSE_GAIN * injector.width() / MOUSE_REFERENCE_WIDTH * mouseSpeed
                : injector.width() / PAD_REFERENCE_WIDTH;
            injector.moveBy(dx * gain, dy * gain);
        }
    }

    /** Wheel steps not yet injected; in touch mode they become a swipe's moves there. */
    private final class ScrollTask implements Task {
        float vertical, horizontal;

        ScrollTask(float vertical, float horizontal) {
            this.vertical = vertical;
            this.horizontal = horizontal;
        }

        @Override public void run() throws Exception {
            injector.scroll(vertical, horizontal);
            if (injector.isSwiping()) worker.schedule(() -> post(injector::endSwipeIfIdle), InputInjector.SWIPE_IDLE_MS + 20, TimeUnit.MILLISECONDS);
        }
    }

    private void enqueue(final Task t) {
        if (worker.isShutdown() || injector == null) return;
        synchronized (pending) {
            // Only with the task not started yet: the order of keys and buttons, and of what came before them, stays exact
            Task tail = pending.peekLast();
            if (t instanceof MoveTask && tail instanceof MoveTask && ((MoveTask) tail).physical == ((MoveTask) t).physical) {
                MoveTask m = (MoveTask) tail;
                m.dx += ((MoveTask) t).dx;
                m.dy += ((MoveTask) t).dy;
                return;
            }
            if (t instanceof ScrollTask && tail instanceof ScrollTask) {
                ScrollTask s = (ScrollTask) tail;
                s.vertical += ((ScrollTask) t).vertical;
                s.horizontal += ((ScrollTask) t).horizontal;
                return;
            }
            pending.addLast(t);
            if (draining) return;
            draining = true;
        }
        scheduleDrain();
    }

    private void scheduleDrain() {
        try {
            worker.execute(this::drain);
        } catch (java.util.concurrent.RejectedExecutionException e) {
            // The executor ended between the check and the submit: run what was accepted, as it would have
            drain();
        }
    }

    private void drain() {
        long until = SystemClock.uptimeMillis() + DRAIN_MS;
        while (true) {
            Task t;
            synchronized (pending) {
                t = pending.pollFirst();
                if (t == null) {
                    draining = false;
                    return;
                }
            }
            try {
                t.run();
            } catch (Exception e) {
                Log.w(TAG, "input failed", e);
                if (!toldInjectionRefused && refused(e)) {
                    toldInjectionRefused = true;
                    synchronized (appDisplays) {
                        if (castPointer) xdesxCastCursor(xdesxFullscreenWindow, xdesxNativeDisplay, false);
                    }
                    message(ShellText.code(ShellText.INJECT_REFUSED));
                }
            }
            if (SystemClock.uptimeMillis() < until) continue;
            synchronized (pending) {
                if (pending.isEmpty()) {
                    draining = false;
                    return;
                }
            }
            if (!worker.isShutdown()) {
                // Let the worker's timers (key repeat, a swipe's end) in between while input keeps coming
                scheduleDrain();
                return;
            }
            until = SystemClock.uptimeMillis() + DRAIN_MS;  // the session ends: finish what was accepted
        }
    }

    /** In touch mode a scroll is a finger on the display, which has to be lifted after a short idle. */
    /**
     * Android turns off the kernel's key repeat and makes its own for real keyboards, which stops at our grab. The newest
     * key held repeats, as on a keyboard. The held state ends it, so releaseAll does too.
     */
    private void startRepeat(final int code) {
        int press = ++repeatPress;
        if (injector.repeats(code)) scheduleRepeat(code, press, KEY_REPEAT_DELAY_MS);
    }

    private void scheduleRepeat(final int code, final int press, long delayMs) {
        worker.schedule(() -> post(() -> {
            if (press != repeatPress || !injector.repeats(code)) return;
            injector.key(code, 2);
            scheduleRepeat(code, press, KEY_REPEAT_MS);
        }), delayMs, TimeUnit.MILLISECONDS);
    }

    private void postScroll(final float vertical, final float horizontal) {
        post(new ScrollTask(vertical, horizontal));
    }

    private void notifyButtonUp() {
        IInjectorListener l = listener;
        try {
            if (l != null) l.onButtonUp();
        } catch (RemoteException ignored) { }
    }

    private void message(String s) {
        IInjectorListener l = listener;
        try {
            if (l != null) l.onMessage(s);
        } catch (RemoteException ignored) { }
    }

    @Override public String configure(IInjectorListener l, final int displayId, final int width, final int height, final String pkg, float speed) {
        if (injector == null) return injectorError;
        if (sessionOver) return OVER;
        link(l);
        mouseSpeed = speed;
        enabled = true;
        inSession = false;
        packageName = pkg;
        // Another app or a new session: game passthrough was the old app's
        if (gameMode) game(false, false);
        this.displayId = displayId;
        post(() -> {
            injector.setProfile(AppInputProfile.forPackage(pkg));
            injector.setDisplay(displayId, width, height);
        });
        // shutdown sets sessionOver before it takes the reader under this lock, so a reader made here is always shut down
        synchronized (this) {
            if (reader == null && !sessionOver) {
                try {
                    reader = new EvdevReader(physical);
                    Evdev.close(-1);  // does nothing, but a failed library load shows here and not in the reader thread
                    reader.start();
                } catch (LinkageError e) {
                    Log.e(TAG, "no evdev", e);
                    reader = null;
                    message(ShellText.code(ShellText.NO_PHYSICAL_INPUT, e.getMessage()));
                }
            }
        }
        return null;
    }

    @Override public void attach(IInjectorListener l, String ownPackage) {
        if (sessionOver) return;
        this.ownPackage = ownPackage;
        link(l);
    }

    /**
     * Backup for daemon(false) and for xdesx being killed without onTaskRemoved: whatever happens to the app, nothing
     * stays grabbed, routed or stranded on the external display. Grabs end with this process. Shizuku may kill it first,
     * so this is best effort. In ShellServer the process stays, and shutdown gives the grabs back. A session that is
     * already over has nothing left to do there, and must not touch the sound route of the next one.
     */
    private synchronized void link(IInjectorListener l) {
        listener = l;
        if (linked) return;
        linked = true;
        try {
            l.asBinder().linkToDeath(() -> {
                boolean desktopSession;
                synchronized(appDisplays) {
                    desktopSession=desktopTarget>=0 || xdesxFullscreenWindow>=0 || !returnedHdmiLaunches.isEmpty();
                    if (xdesxFullscreenWindow>=0) closeXdesxFullscreen();
                    closeReturnedHdmiLaunches();
                    closeDesktopRoute();
                }
                boolean wasOver = sessionOver;
                if (!wasOver) {
                    String left = audio.clear(false);
                    if (left != null) Log.w(TAG, "audio route not cleared: " + left);
                    // Move first: this way apps do not have to reconfigure on a display they are leaving
                    synchronized (appDisplays) {
                        VirtualDisplay d=appDisplays.get(displayId);
                        if (!desktopSession && displayId>=0 && ownPackage!=null && (d==null || !d.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX)))
                            TaskMover.moveAllToPhone(displayId,ownPackage);
                    }
                    output.stop();
                    imes.restoreAll();
                    density.clearOurs();
                    panels.clearOurs();
                    closeWebKeyboard();
                    gamepad.close();
                }
                if (onlyUid == NO_UID) System.exit(0);
                if (!wasOver) shutdown();
            }, 0);
        } catch (RemoteException e) {
            if (onlyUid == NO_UID) System.exit(0);
            shutdown();
        }
    }

    @Override public String setDisplayDensity(int display, int dpi) {
        if (sessionOver) return OVER;
        String r = dpi > 0 ? density.set(display, dpi) : density.clear(display, dpi == 0);
        // A density makes the display service project the display its own way again
        panels.reapplySoon();
        return r;
    }

    @Override public boolean watchClipboard(boolean on) {
        if (sessionOver) return false;
        try {
            if (!on) {
                clipboard().unwatch();
                return true;
            }
            clipboard().watch(() -> {
                IInjectorListener l = listener;
                if (l == null) return;
                String text;
                try {
                    text = clipboard().text();
                } catch (ReflectiveOperationException | RuntimeException e) {
                    return;
                }
                try {
                    l.onClipboard(text);
                } catch (RemoteException ignored) { }
            });
            return true;
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "clipboard watch", e);
            return false;
        }
    }

    @Override public String fitPanel(int display, int width, int height, boolean ours) {
        if (sessionOver) return OVER;
        return panels.fit(display, width, height, ours);
    }


    @Override public String setAppFullscreen(String packageName, boolean on) {
        if (sessionOver) return OVER;
        String[] r = on
            ? exec(AM_TIMEOUT_MS, "/system/bin/am", "compat", "enable", "UNIVERSAL_RESIZABLE_BY_DEFAULT", packageName)
            : exec(AM_TIMEOUT_MS, "/system/bin/am", "compat", "reset", "UNIVERSAL_RESIZABLE_BY_DEFAULT", packageName);
        return r[0];
    }

    @Override public void focusExternal() {
        post(() -> {
            injector.focus(injector.displayId());
            focusStale = false;
        });
    }

    @Override public void gamepadOpen() {
        if (sessionOver) return;
        gamepad.open();
    }

    @Override public void gamepad(int buttons, int hat, int lx, int ly, int rx, int ry, int lt, int rt) {
        if (sessionOver) return;
        gamepad.state(buttons, hat, lx, ly, rx, ry, lt, rt);
    }

    @Override public void gamepadEnd() {
        gamepad.end();
    }

    @Override public void focusDisplay(int display) {
        post(() -> injector.focus(display));
    }

    @Override public android.os.ParcelFileDescriptor captureOutput() {
        if (sessionOver) throw new IllegalStateException(OVER);
        return output.start();
    }

    @Override public void setImeOnDisplay(int display, boolean on) {
        if (sessionOver) return;
        imes.place(display, on);
    }

    @Override public void setWebKeyboard(final String layout) {
        if (sessionOver) return;
        post(() -> {
            webLayout = layout;
            updateWebKeyboard();
            if (takenOver) imes.place(injector.displayId(), webKeyboard != null || ImePlacement.hasPhysicalKeyboard());
        });
    }

    @Override public int displayDefaultDensity(int display) {
        return DensityOverride.defaultDensity(display);
    }

    @Override public String displayUniqueId(int display) {
        return DensityOverride.uniqueId(display);
    }

    @Override public String closeApp(String pkg) {
        if (sessionOver) return OVER;
        return TaskMover.closeApp(pkg);
    }

    @Override public String returnToPhone(int display) {
        return ownPackage == null ? ShellText.code(ShellText.NOT_CONNECTED) : TaskMover.moveAllToPhone(display, ownPackage);
    }

    @Override public void setDisplay(final int displayId, final int width, final int height) {
        if (sessionOver || xdesxNativeDisplay >= 0) return;
        this.displayId = displayId;
        pointer.display(displayId);
        post(() -> {
            int before = injector.displayId();
            injector.setDisplay(displayId, width, height);
            // The candidates follow a taken-over session to its new display, as after a browser reconnects
            if (takenOver && before != displayId) {
                imes.place(before, false);
                if (webKeyboard != null || ImePlacement.hasPhysicalKeyboard()) imes.place(displayId, true);
            }
        });
    }

    /**
     * Game passthrough on or off (GAMING.md). On: only from "keys on the external screen" (grabbed); the mouse is let go
     * and the external display gets the focus, so Android gives the real keyboard and mouse to the app there. Off: grabbed
     * again when {@code regrab}, else left as it is (setForwarding decides). Any thread.
     */
    private void game(boolean on, boolean regrab) {
        EvdevReader r;
        synchronized (this) {
            r = reader;
            if (r == null || sessionOver || on == gameMode || on && !r.isGrabbed()) return;
            gameMode = on;
        }
        r.setGameMode(on);
        if (on) {
            r.setGrabbed(false);
            post(() -> {
                injector.focus(injector.displayId());
                focusStale = false;
            });
        } else if (regrab) {
            r.setGrabbed(true);
        }
        Log.i(TAG, "game passthrough " + (on ? "on" : "off"));
        // After the forwarding change it caused, which is posted too
        post(() -> {
            IInjectorListener l = listener;
            try {
                if (l != null) l.onGameMode(on);
            } catch (RemoteException ignored) { }
        });
    }

    @Override public void setGameMode(boolean on) {
        synchronized (appDisplays) {
            if (fullscreenMouse != null) {
                fullscreenGame(on);
                return;
            }
        }
        game(on, true);
    }

    @Override public void setForwarding(boolean on) {
        if (sessionOver) return;
        // The phone's own switch (Ctrl+Alt+M on the phone, a button) leaves game passthrough and decides by itself
        game(false, false);
        EvdevReader r;
        synchronized (this) {
            r = reader;
        }
        if (r != null) r.setGrabbed(on);
    }

    @Override public void setMouseSpeed(float speed) {
        mouseSpeed = speed;
    }

    @Override public void phoneTouched() {
        if (gameMode) {
            // GAMING.md: touching the phone leaves game passthrough; the keys and mouse are xdesx's again, and the
            // next key brings the focus back to the external display, as after any touch on the phone
            game(false, true);
            post(() -> focusStale = true);
            return;
        }
        focusStale = true;
        // Touching the phone moves focus away. The phone's own mouse buttons press after this, so they still work
        post(injector::cancelTouch);
    }

    @Override public void move(final int dx, final int dy) {
        post(new MoveTask(false, dx, dy));
    }

    @Override public void moveToFraction(final float x, final float y) {
        post(() -> injector.moveTo(x, y));
    }

    @Override public void button(final int button, final boolean down) {
        final int bit = button == 1 ? MotionEvent.BUTTON_PRIMARY : button == 3 ? MotionEvent.BUTTON_SECONDARY : button == 2 ? MotionEvent.BUTTON_TERTIARY : 0;
        if (bit != 0) post(() -> {
            injector.button(bit, down);
            if (!down) notifyButtonUp();
        });
    }

    @Override public void scroll(final int dy, final int dx) {
        // AXIS_VSCROLL is positive for up, AXIS_HSCROLL positive for right
        postScroll(-dy * WHEEL_STEP, dx * WHEEL_STEP);
    }

    /**
     * The phone window does not take focus during an app session, but a dialog or the launcher may have moved it.
     */
    private void fromPhone(final Task t) {
        post(() -> {
            injector.focus(injector.displayId());
            Thread.sleep(FOCUS_SETTLE_MS);
            focusStale = false;
            t.run();
        });
    }

    /** On the web keyboard while there is one, which goes where the focus is like any real keyboard. Otherwise injected. */
    private void typed(final Task onKeyboard, final Task injected) {
        post(() -> {
            // Only a focus that moved away needs settling: two keys of a sentence must not cost two sleeps
            if (focusStale) {
                injector.focus(injector.displayId());
                Thread.sleep(FOCUS_SETTLE_MS);
                focusStale = false;
            }
            if (webKeyboard == null) injected.run();
            else onKeyboard.run();
        });
    }

    @Override public void key(final int scan, final boolean down) {
        // Sources send only presses and releases (INPUT.md §5.4): the repeat is made here, as for grabbed keyboards.
        // The web keyboard is a keyboard of the system's, which repeats by itself.
        typed(() -> webKeyboard.key(scan, down), () -> {
            injector.key(scan, down ? 1 : 0);
            if (down) startRepeat(scan);
        });
    }

    @Override public void touchFrame(final int action, final int[] ids, final float[] x, final float[] y) {
        post(() -> injector.touchFrame(action, ids, x, y));
    }

    @Override public void screenTouch(final int action, final int[] ids, final float[] x, final float[] y) {
        // The touch takes focus to the display, but a key may come before that has settled
        if ((action & MotionEvent.ACTION_MASK) == MotionEvent.ACTION_DOWN) focusStale = true;
        post(() -> injector.screenTouch(action, ids, x, y));
    }

    @Override public int createVirtualDisplay(String name, int width, int height, int dpi, Surface surface, float refreshRate) {
        VirtualDisplay d = null;
        try {
            if (sessionOver) throw new IllegalStateException(OVER);
            d = AppDisplay.create(name, width, height, dpi, surface, refreshRate);
        } finally {
            if (surface != null && (d == null || d.getSurface() != surface)) surface.release();
        }
        synchronized (appDisplays) {
            if (sessionOver) {
                DisplaySurfaces.close(d);
                throw new IllegalStateException(OVER);
            }
            int id = d.getDisplay().getDisplayId();
            appDisplays.put(id, d);
            try {
                if (name.startsWith(AppDisplay.WINDOW_PREFIX) && !name.endsWith("/" + XdesxMacActivity.class.getName())) {
                    String component = name.substring(AppDisplay.WINDOW_PREFIX.length());
                    int profile = component.lastIndexOf('@');
                    windowRecents.begin(id, component.split("/", 2)[0], profile < 0 ? "current" : component.substring(profile + 1));
                    setWindowKeyboard(id,ImePlacement.hasPhysicalKeyboard());
                }
            } catch (RuntimeException | Error failure) {
                releaseXdesxDisplay(id);
                throw failure;
            }
            Log.i(TAG, "display " + id + " made, " + width + "x" + height + " " + dpi + " dpi");
            return id;
        }
    }

    @Override public void setVirtualDisplaySurface(int id, Surface surface) {
        synchronized (appDisplays) {
            DisplaySurfaces.set(appDisplays.get(id), id, surface);
        }
    }

    private ShellClipboard clipboard;

    private synchronized ShellClipboard clipboard() throws ReflectiveOperationException {
        if (clipboard == null) clipboard = new ShellClipboard();
        return clipboard;
    }

    @Override public String clipboardText() {
        try {
            return clipboard().text();
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "clipboard", e);
            return null;
        }
    }

    @Override public void setClipboardText(String text) {
        try {
            clipboard().setText(text);
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "clipboard", e);
        }
    }

    @Override public void resizeVirtualDisplay(int id, int width, int height, int dpi, Surface surface) {
        synchronized (appDisplays) {
            DisplaySurfaces.resize(appDisplays.get(id), id, width, height, dpi, surface);
        }
    }

    @Override public void setVirtualDisplayDensity(int id, int dpi) {
        synchronized (appDisplays) {
            VirtualDisplay d = appDisplays.get(id);
            if (d == null) throw new IllegalArgumentException("no display " + id);
            android.graphics.Point size = new android.graphics.Point();
            d.getDisplay().getRealSize(size);
            d.resize(size.x, size.y, dpi); // the size and the output surface stay what they are
        }
    }

    /** Without DESTROY_CONTENT_ON_REMOVAL the system moves what is left on them to the phone. */
    // Guarded by appDisplays. A pointer crossing into B must not synthesize key-up in A.
    private final HashMap<Integer,InputInjector> windowInputs = new HashMap<>();

    private InputInjector windowInput(int id) {
        InputInjector target = windowInputs.get(id);
        if (target == null) {
            target = injector.forWindow();
            windowInputs.put(id,target);
        }
        return target;
    }

    // Both IDs are private to this desktop session. A fullscreen task retains its original window ID.
    private int phoneImeDisplay = -1;

    private boolean ownsEditorDisplay(int window,int target) {
        return !sessionOver && appDisplays.containsKey(window) && (xdesxNativeDisplay>=0
                ? xdesxFullscreenWindow==window && target==xdesxNativeDisplay
                : xdesxEditor==window && target==window);
    }

    @Override public int xdesxRequestPhoneIme(int window) {
        synchronized (appDisplays) {
            VirtualDisplay vd = appDisplays.get(window);
            if (sessionOver || injector == null || vd == null || !vd.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX)
                    || (vd.getDisplay().getName().endsWith("/"+XdesxMacActivity.class.getName()) &&
                        !macLoginEditors.contains(window))) return -1;
            int target = xdesxNativeDisplay >= 0 ? xdesxNativeDisplay : window;
            if (!ownsEditorDisplay(window,target)) return -1;
            if (phoneImeDisplay!=target && !restorePhoneIme()) return -1;
            if (!imes.target(target,true)) return -1;
            phoneImeDisplay = target;
            post(() -> {
                synchronized (appDisplays) {
                    if (phoneImeDisplay == target && ownsEditorDisplay(window,target)) injector.focus(target);
                }
            });
            return 1;
        }
    }

    @Override public void xdesxManualImeFocus(int window, int display, int phoneTask,
                                                boolean toPhone, long observedAt) {
        post(() -> {
            // Task enumeration may block in system_server. Keep it outside the display lock.
            int controller = visibleControllerTask();
            synchronized (appDisplays) {
                VirtualDisplay vd = appDisplays.get(window);
                if (vd == null || injector == null || !ownsEditorDisplay(window, display)
                        || macWindow(vd) || window == passthroughWindow || fullscreenPassthrough
                        || !vd.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX)) return;
                int target = xdesxNativeDisplay >= 0 ? xdesxNativeDisplay : window;
                if (!KeyRoute.manualImeTarget(window, display, target, phoneTask,
                        controller, SystemClock.uptimeMillis() - observedAt)) return;
                if (toPhone) {
                    if (phoneImeDisplay != display && !restorePhoneIme()) return;
                    if (!imes.target(display, true)) return;
                    phoneImeDisplay = display;
                    injector.focus(0);
                } else {
                    injector.focus(display);
                }
            }
        });
    }

    private int visibleControllerTask() {
        try {
            for (Object info : TaskMover.onDisplay(TaskMover.taskManager(), 0)) {
                if (!TaskMover.visible(info)) continue;
                android.content.ComponentName top = (android.content.ComponentName)
                        info.getClass().getField("topActivity").get(info);
                if (top == null || !top.getPackageName().equals(ownPackage)
                        || !top.getClassName().equals(XdesxActivity.class.getName())) return -1;
                return info.getClass().getField("taskId").getInt(info);
            }
        } catch (ReflectiveOperationException | RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG, "Cannot verify keyboard controller", e);
        }
        return -1;
    }

    private boolean restorePhoneIme() {
        if (phoneImeDisplay < 0) return true;
        boolean restored=setWindowKeyboard(phoneImeDisplay,ImePlacement.hasPhysicalKeyboard());
        if (!restored) return false;
        phoneImeDisplay = -1;
        return true;
    }

    @Override public void xdesxDismissWindowIme(int window,long observedAt) {
        post(() -> {
            synchronized (appDisplays) {
                // A late Back could navigate the app. Never redirect it to a new
                // editor, the phone display, a fullscreen task or a captured window.
                long age=SystemClock.uptimeMillis()-observedAt;
                if (age<0 || age>100 || window<=0 || xdesxNativeDisplay>=0 ||
                        !ownsEditorDisplay(window,window) || window==passthroughWindow ||
                        macLoginEditors.contains(window) || injector==null) return;
                injector.androidKeyOnDisplay(window,android.view.KeyEvent.KEYCODE_BACK);
            }
        });
    }

    @Override public void xdesxRestorePhoneIme() {
        synchronized (appDisplays) { restorePhoneIme(); }
    }

    @Override public void xdesxWindowText(int id, String text) {
        if (text == null || text.isEmpty()) return;
        int nativeTarget = xdesxNativeDisplay;
        post(() -> {
            synchronized (appDisplays) {
                VirtualDisplay vd = appDisplays.get(id);
                if (sessionOver || macLoginEditors.contains(id) || xdesxNativeDisplay != nativeTarget ||
                        vd == null || !vd.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX)) return;
                InputInjector target;
                if (xdesxNativeDisplay >= 0) {
                    if (xdesxFullscreenWindow != id || fullscreenPassthrough || injector.displayId() != nativeTarget) return;
                    target = injector;
                } else {
                    if (xdesxEditor != id && !vd.getDisplay().getName().endsWith("/"+XdesxMacActivity.class.getName())) return;
                    target = windowInput(id);
                    android.graphics.Point size = new android.graphics.Point();
                    vd.getDisplay().getRealSize(size);
                    target.setDisplay(id,size.x,size.y);
                }
                if (target.textCommit(text)) return;
                // Never the Mac's own screen: its login, and its clipboard is the Mac's
                if (vd.getDisplay().getName().endsWith("/"+XdesxMacActivity.class.getName()) || !paste(target,text))
                    message(ShellText.code(ShellText.TEXT_NOT_SENT));
            }
        });
    }

    /** How long an app may take to read the clipboard after Ctrl+V, and the least time between two pastes. */
    private static final long PASTE_READ_MS = 700, PASTE_GAP_MS = 150;
    private long pastedAt;

    /**
     * Text no keyboard has the characters of (Chinese typed in a browser, an emoji) goes in as a paste: the one way that
     * any Android app takes it from outside without being the input method. The clipboard is put back afterwards.
     * On the worker. False when it could not: nothing was changed.
     */
    private boolean paste(InputInjector target, String text) {
        try {
            // ponytail: a fixed gap; an app that reads later than this pastes the second text twice
            long wait = pastedAt + PASTE_GAP_MS - SystemClock.uptimeMillis();
            if (wait > 0) Thread.sleep(wait);
            if (!clipboard().lend(text)) return false;
            target.paste();
            long at = pastedAt = SystemClock.uptimeMillis();
            worker.schedule(() -> { if (pastedAt == at) giveClipboardBack(); }, PASTE_READ_MS, TimeUnit.MILLISECONDS);
            return true;
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "paste text", e);
            giveClipboardBack();
            return false;
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        }
    }

    private void giveClipboardBack() {
        ShellClipboard c = clipboard;
        if (c != null) try { c.giveBack(); }
        catch (ReflectiveOperationException | RuntimeException e) { Log.w(TAG, "clipboard back", e); }
    }

    @Override public void xdesxWindowInput(int id,int w,int h,int op,int x,int y) {
        post(() -> {
            synchronized (appDisplays) {
                if (sessionOver || xdesxNativeDisplay >= 0 || !appDisplays.containsKey(id)) return;
                if (id==passthroughWindow || ((op==4 || op==5) && macLoginEditors.contains(id))) return;
                InputInjector target = windowInput(id);
                // Positions arrive in window pixels (w,h); the display may be larger for its apps.
                android.graphics.Point logical = new android.graphics.Point();
                appDisplays.get(id).getDisplay().getRealSize(logical);
                target.setDisplay(id,logical.x>0?logical.x:w,logical.y>0?logical.y:h);
                if (op==4 || op==5) {
                    // X already supplies keyboard repeat. This event belongs to the X client that received it.
                    target.windowKey(x,op==4,y);
                    return;
                }
                if(op==12 || op==13) {
                    float delta=Float.intBitsToFloat(y);
                    if(!Float.isFinite(delta) || delta==0 || w<=0 || h<=0)return;
                    target.moveTo((float)(short)(x>>>16)/Math.max(1,w-1),(float)(short)x/Math.max(1,h-1));
                    target.scroll(op==13?-delta:0,op==12?delta:0);
                    return;
                }
                target.moveTo((float)x/Math.max(1,w-1),(float)y/Math.max(1,h-1));
                if (op==6) return;
                int b=op & 15;
                boolean down=op<32;
                if (b<=3) target.button(b==1?1:b==2?4:2,down);
                else if (down) target.scroll(b==4?1:b==5?-1:0,b==6?-1:b==7?1:0);
            }
        });
    }

    private void releaseWindowInput(int id) {
        InputInjector target = windowInputs.remove(id);
        if (target == null) return;
        try {
            target.releaseAll();
        } catch (ReflectiveOperationException e) {
            Log.w(TAG,"release window input for display "+id,e);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private volatile int xdesxNativeDisplay=-1;

    // Owned by the window whose task is on HDMI, independent of the phone Activity's focus.
    private volatile int xdesxFullscreenWindow = -1;
    private EvdevReader fullscreenMouse;
    private FullscreenDevices desktopDevices, fullscreenDevices;
    private DesktopMouse desktopPad;
    private int desktopTarget=-1;
    private final ImePlacement desktopIme=new ImePlacement();
    // The shell command syntax is stable across versions with different IWindowManager signatures.
    @Override public synchronized String hdmiRotationPolicy(int display, String unique, String policy) {
        if (display <= 0 || unique == null || !unique.startsWith("local:")
                || !unique.equals(DensityOverride.uniqueId(display))) return null;
        String id = Integer.toString(display);
        if (policy != null) {
            if (!policy.matches("(default|disabled|enabled|enabled_if_no_auto_rotation)/(free|lock [0-3])")) return null;
            String[] parts = policy.split("/");
            String[] rotation = parts[1].split(" ");
            String[] apply = rotation.length == 2
                    ? exec(1500, "/system/bin/cmd","window","user-rotation","-d",id,"lock",rotation[1])
                    : exec(1500, "/system/bin/cmd","window","user-rotation","-d",id,"free");
            if (apply[0] != null || !unique.equals(DensityOverride.uniqueId(display))) return null;
            if (exec(1500,"/system/bin/cmd","window","fixed-to-user-rotation","-d",id,parts[0])[0] != null) return null;
        }
        String[] fixed = exec(1500,"/system/bin/cmd","window","fixed-to-user-rotation","-d",id);
        String[] rotation = exec(1500,"/system/bin/cmd","window","user-rotation","-d",id);
        String value = fixed[1].trim()+"/"+rotation[1].trim();
        return fixed[0] == null && rotation[0] == null && unique.equals(DensityOverride.uniqueId(display))
                && value.matches("(default|disabled|enabled|enabled_if_no_auto_rotation)/(free|lock [0-3])") ? value : null;
    }

    @Override public android.graphics.Point xdesxHdmiSize(int display,String id,android.graphics.Point expected,android.graphics.Point target) {
        synchronized(appDisplays) {
            if (display<=0 || appDisplays.containsKey(display) || id==null || !id.startsWith("local:")
                    || !id.equals(DensityOverride.uniqueId(display))) return null;
            try {
                Object wm=DensityOverride.windowManager();
                android.graphics.Point base=new android.graphics.Point();
                java.lang.reflect.Method get=wm.getClass().getMethod("getBaseDisplaySize",int.class,android.graphics.Point.class);
                get.invoke(wm,display,base);
                if (base.equals(expected) && target!=null && target.x>0 && target.y>0) {
                    wm.getClass().getMethod("setForcedDisplaySize",int.class,int.class,int.class)
                            .invoke(wm,display,target.x,target.y);
                    get.invoke(wm,display,base);
                }
                return base;
            } catch (ReflectiveOperationException | RuntimeException e) {
                Log.w(TAG,"HDMI fullscreen size",e);
                return null;
            }
        }
    }

    @Override public int xdesxHdmiDensity(int display,String unique,int expected,int target) {
        synchronized(appDisplays) {
            if (display<=0 || appDisplays.containsKey(display)) return -1;
            return DensityOverride.scoped(display,unique,expected,target);
        }
    }
    @Override public boolean movePhoneDesktop(int source,int target,int task) {
        synchronized(appDisplays) {
            if (sessionOver || task<0 || xdesxFullscreenWindow>=0) return false;
            if (source==android.view.Display.DEFAULT_DISPLAY) {
                VirtualDisplay phone=appDisplays.get(target);
                if (phone==null) return target>0 && TaskMover.moveWindowTask(source,target,ownPackage,task)==task;
                return AppDisplay.PHONE_DESKTOP.equals(phone.getDisplay().getName())
                        && TaskMover.returnDesktopHost(target,ownPackage,task);
            }
            VirtualDisplay phone=appDisplays.get(source);
            if (!(phone!=null ? AppDisplay.PHONE_DESKTOP.equals(phone.getDisplay().getName()) : source>0 && source==desktopTarget)
                    || target<=0 || appDisplays.containsKey(target)) return false;
            return TaskMover.moveWindowTask(source,target,ownPackage,task)==task;
        }
    }

    @Override public boolean recoverDetachedFullscreen(int window,int removed) {
        synchronized(appDisplays) {
            if (window!=xdesxFullscreenWindow || removed!=xdesxNativeDisplay || window<=0 ||
                    DensityOverride.uniqueId(removed)!=null || !appDisplays.containsKey(window)) return false;
            // Android may have moved this exact task onto the phone before notifying us.
            int task=ownedFullscreenTask;
            boolean restored=ownedFullscreenUser>=0 && (TaskMover.taskUser(task,window)==ownedFullscreenUser ||
                    (TaskMover.taskUser(task,0)==ownedFullscreenUser &&
                     TaskMover.moveWindowTask(0,window,ownedFullscreenPackage,task)==task));
            if (restored && hdmiLaunch!=null) returnedHdmiLaunches.put(window,hdmiLaunch);
            xdesxTasks.fullscreen(window,-1,-1,null);
            leaveXdesxFullscreen();
            if (restored && macLoginEditors.contains(window)) xdesxWindowFocus(window,true);
            return restored;
        }
    }

    private boolean setWindowKeyboard(int display, boolean hardware) {
        // Keep the app as the actual IME editor, including composition and password fields.
        // FALLBACK draws its keyboard on the phone; LOCAL anchors hardware IME candidates.
        return imes.target(display, !hardware);
    }

    private int receiverDisplay = -1;
    private volatile boolean castPointer;

    @Override public boolean routeXdesxReceiver(int id) {
        synchronized (appDisplays) {
            if (!routeXdesxdesxtop(id)) return false;
            receiverDisplay = id;
            return true;
        }
    }

    // Only the owning fullscreen task on the current wireless display can switch.
    // Use the existing software mouse path so the injector reports the same
    // coordinates that Android receives. Leave the HDMI and game routes alone.
    @Override public boolean xdesxCastCursor(int window, int display, boolean enable) {
        synchronized (appDisplays) {
            if (display <= 0 || display != receiverDisplay || display != xdesxNativeDisplay
                    || window != xdesxFullscreenWindow || fullscreenMouse == null) return false;
            if (enable && (sessionOver || toldInjectionRefused || fullscreenPassthrough || ownPackage.equals(fullscreenGamePackage)
                    || injector == null || desktopDevices == null || listener == null)) return false;
            if (castPointer == enable) return true;
            if (enable && !securePointer && !fullscreenMouse.tryCastMouse()) return false;
            castPointer = enable;
            if (!enable && !securePointer) fullscreenMouse.setGrabbed(false);
            post(() -> {
                if (display != xdesxNativeDisplay || window != xdesxFullscreenWindow || castPointer != enable) return;
                pointer.show(!enable && !fullscreenPassthrough && (securePointer || padPointerVisible));
                injector.releaseAll();
                if (enable) injector.reportCursor();
            });
            return true;
        }
    }

    // A window session borrows the desktop's descriptor routes. Keep one owner for restoration.
    private int passthroughWindow=-1;
    private IWindowPassthrough passthroughClient;
    private EvdevReader windowHotkey;

    @Override public boolean windowPassthrough(int id,IWindowPassthrough callback) {
        synchronized (appDisplays) {
            if (callback==null) {
                if (passthroughWindow==id) endWindowPassthrough();
                return true;
            }
            VirtualDisplay window=appDisplays.get(id), desktop=appDisplays.get(desktopTarget);
            if (sessionOver || phoneLoginActive || xdesxNativeDisplay>=0 || desktopDevices==null ||
                    desktop==null || !AppDisplay.PHONE_DESKTOP.equals(desktop.getDisplay().getName()) ||
                    id!=xdesxEditor || window==null || passthroughWindow>=0) return false;
            String name=window.getDisplay().getName();
            if (!name.startsWith(AppDisplay.WINDOW_PREFIX) || name.endsWith("/"+XdesxMacActivity.class.getName())) return false;
            releaseWindowInput(id);
            if (!desktopDevices.passthrough(id)) {
                desktopDevices.passthrough(-1);
                return false;
            }
            passthroughWindow=id;
            passthroughClient=callback;
            windowHotkey=new EvdevReader(fullscreenInput,true);
            windowHotkey.setHotkeyEnabled(true);
            windowHotkey.setGameMode(true);
            windowHotkey.start();
            post(()->{ synchronized(appDisplays) { if (passthroughClient==callback) injector.focus(id); } });
            return true;
        }
    }

    private void endWindowPassthrough() {
        if (passthroughWindow<0) return;
        passthroughWindow=-1;
        windowHotkey.shutdown();
        windowHotkey=null;
        if (desktopDevices!=null) desktopDevices.passthrough(-1);
        try { passthroughClient.ended(); } catch(RemoteException ignored) {}
        passthroughClient=null;
    }

    private boolean phoneLoginActive;
    @Override public void phoneLoginKeyboard(boolean active) {
        synchronized (appDisplays) {
            if (active) endWindowPassthrough();
            phoneLoginActive=active;
            if (desktopDevices!=null) desktopDevices.phoneLogin(active);
        }
    }

    @Override public void wiredDisplayChanged(int id) {
        if (!sessionOver) panels.wiredChanged(id);
    }

    @Override public boolean routeXdesxdesxtop(int id) {
        synchronized(appDisplays) {
            if(sessionOver || xdesxFullscreenWindow>=0) return false;
            if(desktopDevices!=null && desktopTarget!=id) closeDesktopRoute();
            if(id<=0) return false;
            if(desktopDevices!=null) return true;
            try {
                desktopDevices=new FullscreenDevices(id);
                desktopDevices.phoneLogin(phoneLoginActive);
                routeEditorKeyboard(xdesxEditor);
                desktopPad=new DesktopMouse();
                desktopTarget=id;
                desktopIme.place(id,true);
                if (!appDisplays.containsKey(id)) panels.wiredRoute(id);
                return true;
            } catch(Exception | LinkageError e) {
                closeDesktopRoute();
                Log.w(TAG,"desktop native pointer unavailable",e);
                return false;
            }
        }
    }
    @Override public void desktopMouse(int op,float x,float y) {
        synchronized(appDisplays) {
            if (securePointer || castPointer) {
                post(() -> {
                    if (op==1) injector.moveBy(x,y);
                    else if (op==2) injector.button((int)x==1?1:(int)x==2?4:2,y!=0);
                    else if (op==3) injector.scroll(-y,x);
                });
                return;
            }
            if(desktopPad==null && !linearFullscreenPad) restoreDesktopPad();
            if(desktopPad!=null) try {desktopPad.input(op,x,y);}
            catch(java.io.IOException e){Log.w(TAG,"desktop touchpad report",e);}
        }
    }
    // A UHID mouse still attached as the only Android pointer can leave a second arrow
    // over a third-party fullscreen activity. Suspend only our own device for this route.
    private volatile boolean linearFullscreenPad;
    @Override public boolean xdesxLinearFullscreenPad(int display,boolean enable) {
        synchronized(appDisplays) {
            if(display<0 || display!=xdesxNativeDisplay || fullscreenPassthrough) return false;
            if(enable && !linearFullscreenPad && desktopPad!=null) {
                try {desktopPad.close();} catch(java.io.IOException e){Log.w(TAG,"close phone mouse",e);}
                desktopPad=null;
            } else if(!enable && linearFullscreenPad) restoreDesktopPad();
            linearFullscreenPad=enable;
            if(!enable && padPointerVisible && !securePointer) {
                padPointerVisible=false;
                post(()->{if(!padPointerVisible && !securePointer && xdesxNativeDisplay==display) pointer.show(false);});
            }
            return enable;
        }
    }
    private void restoreDesktopPad() {
        if(desktopDevices!=null && desktopPad==null && !browserMouse) {
            try {desktopPad=new DesktopMouse();}
            catch(java.io.IOException e){Log.w(TAG,"restore phone mouse",e);}
        }
    }

    private void closeDesktopRoute() {
        panels.wiredRoute(-1);
        receiverDisplay = -1;
        endWindowPassthrough();
        if(desktopPad!=null) try {desktopPad.close();} catch(java.io.IOException ignored) {}
        desktopPad=null;
        if(desktopDevices!=null) desktopDevices.close();
        desktopIme.restoreAll();
        desktopDevices=null;desktopTarget=-1;phoneDesktopBlurredEditor=-1;

    }
    private volatile boolean padPointerVisible;
    // The watcher and its owner are scoped to one move of one task onto HDMI.
    private FullscreenSecureWatch secureWatch;
    private boolean secureWindow, securePointer;

    // A browser's mouse says where the pointer is, and Android's own cannot be put there: until fullscreen ends every
    // mouse and the phone's touchpad move the one drawn here, as over a protected window. Ours goes, or its arrow stays.
    private volatile boolean browserMouse;
    private void browserMouse() {
        if (browserMouse) return;
        synchronized (appDisplays) {
            if (fullscreenMouse == null || fullscreenPassthrough) return;
            browserMouse = true;
            if (desktopPad != null) try { desktopPad.close(); }
            catch (java.io.IOException e) { Log.w(TAG, "close phone mouse", e); }
            desktopPad = null;
            updateSecurePointer();
        }
    }

    private void updateSecurePointer() {
        boolean enabled = (secureWindow || browserMouse) && !fullscreenPassthrough && fullscreenMouse != null;
        if (enabled == securePointer) return;
        securePointer = enabled;
        fullscreenMouse.setGrabbed(enabled || castPointer);
        post(() -> {
            injector.releaseAll();
            pointer.show(!castPointer && (enabled || (linearFullscreenPad && padPointerVisible)));
            Log.i(TAG, "protected fullscreen cursor " + (enabled ? "software" : "system"));
        });
    }

    // A fullscreen task on the external display may carry FLAG_SECURE (a browser's protected page, a player, a
    // banking app): the system then hides every pointer it knows, ours included, so the desktop mouse gets one drawn
    // here. Whichever window is secure decides, not which application it is.
    private void watchSecureCursor(int display, EvdevReader owner) {
        try {
            secureWatch = new FullscreenSecureWatch(display, secure -> post(() -> {
                synchronized (appDisplays) {
                    if (fullscreenMouse != owner || secureWatch == null) return;
                    secureWindow = secure;
                    if (desktopDevices != null) updateSecurePointer();
                    IInjectorListener events = listener;
                    if (events != null) events.onFullscreenSecure(xdesxFullscreenWindow, secure);
                }
            }));
            secureWatch.start();
        } catch (RuntimeException | LinkageError e) {
            stopSecureWatch();
            Log.w(TAG, "protected fullscreen cursor unavailable", e);
        }
    }

    private void stopSecureWatch() {
        if (secureWatch != null) {
            try { secureWatch.unregister(); } catch (RuntimeException | LinkageError ignored) {}
            secureWatch = null;
        }
        secureWindow = securePointer = false;
    }

    private final EvdevReader.Sink fullscreenInput = new EvdevReader.Sink() {
        public void onMove(int dx, int dy) { physical.onMove(dx, dy); }
        public void onWheel(int vertical, int horizontal) { physical.onWheel(vertical, horizontal); }
        public void onButton(int code, boolean down) { physical.onButton(code, down); }
        public void onKey(int code, int value) { physical.onKey(code, value); }
        public void onDeviceCount(int count, boolean removed) {
            if (removed) post(injector::releaseAll);
        }
        public void onForwarding(boolean on, int count) { }
        public void onNativeMouseUsed() {
            if (padPointerVisible) {
                padPointerVisible = false;
                post(() -> { if (!padPointerVisible && xdesxNativeDisplay >= 0) pointer.show(false); });
            }
        }
        public void onModifiersUp() { }
        public void onKeyboardUsed() { }
        public void onWindowKey() {
            final int window;
            synchronized (appDisplays) {
                if (Thread.currentThread() != fullscreenMouse || xdesxFullscreenWindow < 0) return;
                window = xdesxFullscreenWindow;
            }
            post(() -> {
                IInjectorListener l = listener;
                if (l != null && window == xdesxFullscreenWindow) l.onReturnToWindow(window);
            });
        }
        public void onGameKey() {
            synchronized (appDisplays) {
                if (Thread.currentThread()==windowHotkey) endWindowPassthrough();
                else if (Thread.currentThread()==fullscreenMouse) fullscreenGame(!fullscreenPassthrough);
            }
        }
    };

    private volatile boolean fullscreenPassthrough;
    private String fullscreenGamePackage;
    private final Runnable checkGameFront = () -> {
        synchronized (appDisplays) {
            if (!fullscreenPassthrough) return;
            String front = TaskMover.topPackage(xdesxNativeDisplay, ownPackage);
            // topPackage has no name for xdesx itself, which shows the Mac
            if (front != null && !front.equals(ownPackage.equals(fullscreenGamePackage) ? "" : fullscreenGamePackage)) fullscreenGame(false);
        }
    };

    // Caller holds appDisplays, which also serializes task moves and mouse teardown.
    private void fullscreenGame(boolean on) {
        if (fullscreenGamePackage == null || fullscreenMouse == null || fullscreenPassthrough == on) return;
        fullscreenPassthrough = on;
        if (on && castPointer) {
            castPointer = false;
            fullscreenMouse.setGrabbed(false);
        }
        updateSecurePointer();
        xdesxTasks.gameFrontChanged(on ? checkGameFront : null);
        fullscreenMouse.setGameMode(on);
        if (desktopDevices==null && fullscreenDevices == null) fullscreenMouse.setGrabbed(!on);
        final int target = xdesxNativeDisplay;
        post(() -> {
            if (target != xdesxNativeDisplay || fullscreenPassthrough != on) return;
            injector.releaseAll();
            pointer.show(!on && ((desktopDevices==null && fullscreenDevices == null) || padPointerVisible || securePointer));
            if (on) injector.focus(target);
            IInjectorListener l = listener;
            if (l != null) l.onGameMode(on);
        });
    }

    private int ownedFullscreenTask=-1, ownedFullscreenUser=-1;
    private String ownedFullscreenPackage;
    private HdmiLaunch hdmiLaunch;
    // The activity can finish on its private display and leave a detached recent entry afterwards.
    private final HashMap<Integer,HdmiLaunch> returnedHdmiLaunches=new HashMap<>();

    private void closeReturnedHdmiLaunches() {
        for (HdmiLaunch returned:returnedHdmiLaunches.values()) returned.closeExcept(-1);
        returnedHdmiLaunches.clear();
    }

    private void closeXdesxFullscreen() {
        if (hdmiLaunch!=null) {
            hdmiLaunch.activeTask();
            hdmiLaunch.closeExcept(-1);
        } else TaskMover.closeOwnedTask(ownedFullscreenTask,ownedFullscreenUser,ownedFullscreenPackage);
        leaveXdesxFullscreen();
    }

    private void leaveXdesxFullscreen() {
        ownedFullscreenTask=ownedFullscreenUser=-1;
        ownedFullscreenPackage=null;
        hdmiLaunch=null;
        int external = xdesxNativeDisplay;
        stopSecureWatch();
        if (fullscreenDevices != null) {
            fullscreenDevices.close();
            fullscreenDevices = null;
        }
        if (phoneImeDisplay == external) phoneImeDisplay = -1;
        imes.place(external, false);
        boolean padClosed = linearFullscreenPad || browserMouse;
        padPointerVisible = castPointer = browserMouse = false;
        if (padClosed) restoreDesktopPad();
        linearFullscreenPad=false;
        xdesxNativeDisplay = -1;
        xdesxFullscreenWindow = -1;
        fullscreenGamePackage = null;
        xdesxTasks.gameFrontChanged(null);
        fullscreenPassthrough = false;
        if (fullscreenMouse != null) {
            fullscreenMouse.setGrabbed(false);
            fullscreenMouse.shutdown();
            fullscreenMouse = null;
        }
        post(() -> {
            injector.releaseAll();
            pointer.release();
        });
    }

    @Override public void resizeXdesxFullscreen(int window,int target,int width,int height,boolean rotated) {
        post(() -> {
            if (!sessionOver && target==xdesxNativeDisplay && window==xdesxFullscreenWindow)
                injector.resizeFullscreen(target,width,height,rotated);
        });
    }

    @Override public void xdesxNativeInput(int op,float x,float y) {
        int display=xdesxNativeDisplay;
        if (display<0) return;
        if (op==5) browserMouse();
        post(() -> {
            if (xdesxNativeDisplay!=display || fullscreenPassthrough) return;
            if (!castPointer && (fullscreenDevices != null || linearFullscreenPad) && op >= 1 && op <= 3 && !padPointerVisible) {
                padPointerVisible = true;
                pointer.show(true);
            }
            switch (op) {
                case 1: injector.moveBy(x,y); break;
                case 2: injector.button((int)x==1?1:(int)x==2?4:2,y!=0); break;
                case 3: injector.scroll(-y,x); break;
                case 5: injector.placeAt(x,y); break;
                case 4:
                    synchronized (appDisplays) {
                        if (display!=xdesxNativeDisplay || macLoginEditors.contains(xdesxFullscreenWindow)) return;
                    }
                    injector.key((int)x,y!=0?1:0);
                    break;
            }
        });
    }

    @Override public int moveXdesxTask(int window, int external, String pkg, int task, boolean enter, android.graphics.Bitmap cursor,int hotspot,int width,int height) {
        return transitionXdesxTask(window,external,pkg,task,enter,cursor,hotspot,width,height,null);
    }

    @Override public int startXdesxFullscreen(int window,int external,String component,android.graphics.Bitmap cursor,int hotspot,int width,int height) {
        return transitionXdesxTask(window,external,component.split("/",2)[0],-1,true,cursor,hotspot,width,height,component);
    }

    private int transitionXdesxTask(int window,int external,String pkg,int task,boolean enter,android.graphics.Bitmap cursor,
                                    int hotspot,int width,int height,String launch) {
        synchronized (appDisplays) {
            VirtualDisplay d=appDisplays.get(window);
            if (sessionOver || d==null || external<=0 || (appDisplays.containsKey(external) &&
                    !AppDisplay.PHONE_DESKTOP.equals(appDisplays.get(external).getDisplay().getName())) ||
                !d.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX+pkg+"/")) return -1;
            if (launch!=null && !(AppDisplay.WINDOW_PREFIX+launch).equals(d.getDisplay().getName())) return -1;
            if (enter ? xdesxFullscreenWindow >= 0 : xdesxFullscreenWindow != window) return -1;
            endWindowPassthrough();
            if (enter && desktopDevices==null) {
                try { fullscreenDevices = new FullscreenDevices(external); }
                catch (Exception | LinkageError e) { Log.w(TAG, "native input association unavailable", e); }
            }
            if (enter && fullscreenDevices == null && desktopDevices == null) {
                try { Evdev.close(-1); }
                catch (LinkageError e) { Log.w(TAG, "fullscreen mouse unavailable", e); return -1; }
            }
            EvdevReader mouse = null;
            if (enter) {
                mouse = new EvdevReader(fullscreenInput, true);
                if (desktopDevices==null && fullscreenDevices == null && !mouse.claimFullscreenMice()) {
                    mouse.closeAll();
                    Log.w(TAG, "Cannot claim fullscreen mouse devices");
                    return -1;
                }
            }
            HdmiLaunch direct=launch==null ? null : HdmiLaunch.start(launch,external);
            int moved;
            if (launch!=null) moved=direct==null?-1:direct.activeTask();
            else if (!enter && hdmiLaunch!=null) {
                int active=hdmiLaunch.activeTask();
                moved=active<0?-1:TaskMover.moveWindowTask(external,window,pkg,active);
            } else moved=TaskMover.moveWindowTask(enter?window:external,enter?external:window,pkg,task);
            if (moved >= 0 && enter) {
                restorePhoneIme();
                if (xdesxEditor != window) releaseWindowInput(xdesxEditor);
                releaseWindowInput(window);
                if (desktopDevices!=null) desktopDevices.keyboardEditor(-1);
                xdesxNativeDisplay = external;
                xdesxFullscreenWindow = window;
                hdmiLaunch=direct;
                ownedFullscreenTask=moved;
                ownedFullscreenUser=TaskMover.taskUser(moved,external);
                ownedFullscreenPackage=pkg;
                xdesxTasks.fullscreen(window, external, moved,direct);
                boolean nativeDevices = fullscreenDevices != null || desktopDevices!=null;
                if (!pkg.equals(ownPackage) || macLoginEditors.contains(window))
                    setWindowKeyboard(external,ImePlacement.hasPhysicalKeyboard());
                post(() -> {
                    injector.setDisplay(external,width,height);
                    injector.moveTo(.5f,.5f);
                    pointer.set(external,cursor,hotspot,0,!nativeDevices,width/2,height/2);
                    if (nativeDevices) injector.focus(external);
                });
                fullscreenGamePackage = pkg;
                mouse.setHotkeyEnabled(true);
                fullscreenMouse = mouse;
                fullscreenMouse.start();
                watchSecureCursor(external,mouse);
            } else if (moved >= 0) {
                if (hdmiLaunch!=null) {
                    hdmiLaunch.closeExcept(moved);
                    returnedHdmiLaunches.put(window,hdmiLaunch);
                }
                xdesxTasks.fullscreen(window, -1, -1,null);
                leaveXdesxFullscreen();
                if (pkg.equals(ownPackage) && !macLoginEditors.contains(window))
                    post(() -> injector.focus(desktopTarget>0?desktopTarget:android.view.Display.DEFAULT_DISPLAY));
                else
                    xdesxWindowFocus(window, true);
            } else if (mouse != null) {
                if (direct!=null) direct.closeExcept(-1);
                mouse.closeAll();
                if (fullscreenDevices != null) { fullscreenDevices.close(); fullscreenDevices = null; }
            }
            return moved;
        }
    }

    /** Pin the notification to the established task on its owned window display. Fail closed
     * on systems that cannot provide task targeting rather than sending an unplaced intent. */
    @Override public int openXdesxNotification(int display, android.app.PendingIntent intent) {
        synchronized (appDisplays) {
            VirtualDisplay vd=appDisplays.get(display);
            if (sessionOver || display<=0 || vd==null || xdesxNativeDisplay>=0 || intent==null
                    || android.os.Build.VERSION.SDK_INT<31 || !intent.isActivity()) return XdesxWindow.OPEN_FAILED;
            String pkg=intent.getCreatorPackage();
            android.os.UserHandle user=intent.getCreatorUserHandle();
            if (pkg==null || user==null || !vd.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX+pkg+"/")) return XdesxWindow.OPEN_FAILED;
            long identity=Binder.clearCallingIdentity();
            try {
                Object atm=TaskMover.taskManager();
                java.util.List<?> tasks=(java.util.List<?>)atm.getClass()
                        .getMethod("getAllRootTaskInfosOnDisplay",int.class).invoke(atm,display);
                for (Object info:tasks) {
                    if (!TaskMover.hasBasePackage(info,pkg) || info.getClass().getField("userId").getInt(info)!=user.hashCode())
                        continue;
                    int task=info.getClass().getField("taskId").getInt(info);
                    if (task<0) continue;
                    android.app.ActivityOptions options=android.app.ActivityOptions.makeBasic();
                    options.setLaunchDisplayId(display);
                    options.getClass().getMethod("setLaunchTaskId",int.class).invoke(options,task);
                    if (android.os.Build.VERSION.SDK_INT>=34)
                        options.setPendingIntentBackgroundActivityStartMode(android.app.ActivityOptions.MODE_BACKGROUND_ACTIVITY_START_ALLOWED);
                    intent.send(AppDisplay.shellContext().createDisplayContext(vd.getDisplay()),0,null,null,null,null,options.toBundle());
                    return XdesxWindow.OPEN_SENT;
                }
                // The normal launcher command may return before Android publishes its root task.
                return XdesxWindow.WAIT_FOR_TASK;
            } catch (ReflectiveOperationException | android.app.PendingIntent.CanceledException | RuntimeException e) {
                Log.w(TAG,"open desktop notification",e);
            } finally { Binder.restoreCallingIdentity(identity); }
            return XdesxWindow.OPEN_FAILED;
        }
    }

    @Override public android.graphics.Rect xdesxPortraitBounds(int display, String pkg) {
        android.graphics.Point size = new android.graphics.Point();
        synchronized (appDisplays) {
            VirtualDisplay vd = appDisplays.get(display);
            if (display > 0 && display == xdesxNativeDisplay && pkg != null && pkg.equals(ownedFullscreenPackage)) {
                try {
                    android.view.Display output = AppDisplay.shellContext()
                            .getSystemService(android.hardware.display.DisplayManager.class).getDisplay(display);
                    if (output == null) return null;
                    output.getRealSize(size);
                } catch (ReflectiveOperationException | RuntimeException e) { return null; }
            } else {
                if (vd == null || !vd.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX)) return null;
                vd.getDisplay().getRealSize(size);
            }
        }
        return TaskMover.portraitBounds(display, pkg, size.x, size.y);
    }

    private final XdesxWindowRecents windowRecents=new XdesxWindowRecents();
    private final XdesxTaskWatch xdesxTasks=new XdesxTaskWatch(windowRecents);
    void checkWindowTasks() { xdesxTasks.recheck(); }
    @Override public void watchXdesxWindow(int display,IXdesxWindowListener callback) {
        synchronized (appDisplays) {
            VirtualDisplay d=appDisplays.get(display);
            if (callback!=null && d!=null && d.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX)) xdesxTasks.add(display,callback);
        }
    }

    // Guarded by appDisplays; ignore a late FocusOut from the previous X window.
    private int xdesxEditor = -1;
    private int phoneDesktopBlurredEditor = -1;
    @Override public boolean xdesxMacLoginEditor(int window, boolean active) {
        synchronized (appDisplays) {
            VirtualDisplay vd=appDisplays.get(window);
            if (sessionOver || vd==null || vd.getDisplay()==null || ownPackage==null || !vd.getDisplay().getName().equals(
                    AppDisplay.WINDOW_PREFIX+ownPackage+"/"+XdesxMacActivity.class.getName())) return false;
            if (!(active ? macLoginEditors.add(window) : macLoginEditors.remove(window))) return true;

            // Keep the private window ready for a return from fullscreen. Only the
            // foreground editor may change a physical route or raise its task.
            boolean fullscreen=xdesxFullscreenWindow==window;
            int destination=fullscreen ? xdesxNativeDisplay : window;
            if (active) {
                boolean hardware=ImePlacement.hasPhysicalKeyboard();
                setWindowKeyboard(window,hardware);
                if (fullscreen) setWindowKeyboard(destination,hardware);
            } else {
                if (phoneImeDisplay==destination || phoneImeDisplay==window) phoneImeDisplay=-1;
                imes.place(window,false);
                if (fullscreen) imes.place(destination,false);
            }
            if (xdesxNativeDisplay<0 && xdesxEditor==window) routeEditorKeyboard(window);
            if (active && ownsEditorDisplay(window,destination)) post(() -> {
                synchronized (appDisplays) {
                    if (macLoginEditors.contains(window) && ownsEditorDisplay(window,destination))
                        injector.focus(destination);
                }
            });
            return true;
        }
    }

    @Override public void refreshWindowKeyboard() {
        post(() -> {
            synchronized (appDisplays) {
                boolean hardware=ImePlacement.hasPhysicalKeyboard();
                if (xdesxNativeDisplay>0 && xdesxNativeDisplay!=phoneImeDisplay && ownedFullscreenPackage!=null
                        && (!ownedFullscreenPackage.equals(ownPackage) || macLoginEditors.contains(xdesxFullscreenWindow)))
                    setWindowKeyboard(xdesxNativeDisplay,hardware);
                for (InputInjector target:windowInputs.values()) target.refreshKeyboardLayout();
                for (VirtualDisplay vd:appDisplays.values()) {
                    android.view.Display display=vd.getDisplay();
                    if (display!=null && display.getDisplayId()!=phoneImeDisplay && display.getName().startsWith(AppDisplay.WINDOW_PREFIX)
                            && (!display.getName().endsWith("/"+XdesxMacActivity.class.getName()) ||
                                macLoginEditors.contains(display.getDisplayId())))
                        setWindowKeyboard(display.getDisplayId(),hardware);
                }
            }
        });
    }

    private static boolean macWindow(VirtualDisplay d) {
        return d.getDisplay().getName().endsWith("/"+XdesxMacActivity.class.getName());
    }

    // A new output creates a new physical keyboard route even when X focus did not change.
    private void routeEditorKeyboard(int id) {
        if (desktopDevices==null) return;
        VirtualDisplay vd=appDisplays.get(id);
        boolean login=macLoginEditors.contains(id);
        boolean androidEditor=vd!=null && (login || !macWindow(vd));
        desktopDevices.keyboardEditor(androidEditor?id:-1,login);
    }

    // Called on the input queue under appDisplays, before raising the next task.
    // Only the outgoing app's display may relinquish a phone IME. Never synthesize
    // Back here: a stale event can navigate the user's app or dismiss a dialog.
    private final WindowImeHandoff windowIme = new WindowImeHandoff();

    private void relinquishWindowIme(int next) {
        int old = KeyRoute.outgoingEditor(xdesxEditor, phoneDesktopBlurredEditor, next);
        if (old <= 0 || xdesxNativeDisplay >= 0 || !imes.onPhone(old)) return;
        VirtualDisplay source = appDisplays.get(old);
        if (source == null || !source.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX)
                || !KeyRoute.sharedEditorFocus(android.os.Build.VERSION.SDK_INT, macWindow(source))) return;
        windowIme.hide(old);
    }

    @Override public void xdesxWindowFocus(int id, boolean focused) {
        post(() -> {
            synchronized (appDisplays) {
                if (sessionOver || xdesxNativeDisplay >= 0 || !appDisplays.containsKey(id)) return;
                if (passthroughWindow>=0 && (focused ? id!=passthroughWindow : id==passthroughWindow))
                    endWindowPassthrough();
                if (focused) {
                    if (xdesxEditor != id) {
                        relinquishWindowIme(id);
                        restorePhoneIme();
                        releaseWindowInput(xdesxEditor);
                        Log.i(TAG, "X editor focus: display " + id);
                    }
                    routeEditorKeyboard(id);
                    xdesxEditor = id;
                    // Returning from an X popup restores keyboard routing. Raising the same
                    // Android task again can make HyperOS recreate its activity.
                    if (phoneDesktopBlurredEditor != id && !agentShows()) injector.focus(id);
                    phoneDesktopBlurredEditor = -1;
                } else if (xdesxEditor == id) {
                    VirtualDisplay desktop=appDisplays.get(desktopTarget);
                    boolean phoneDesktop=desktop!=null && AppDisplay.PHONE_DESKTOP.equals(desktop.getDisplay().getName());
                    // The internal desktop doesn't raise an Android task on blur. Defer
                    // the handoff so returning from an X grab keeps the same editor.
                    if (desktopTarget > 0 && !phoneDesktop) relinquishWindowIme(desktopTarget);
                    if (desktopDevices!=null) desktopDevices.keyboardEditor(-1);
                    xdesxEditor = -1;
                    restorePhoneIme();
                    releaseWindowInput(id);
                    // The phone desktop handles launcher focus inside X. Raising its Android
                    // task as well can relaunch the previous activity on a uiMode change.
                    phoneDesktopBlurredEditor = phoneDesktop ? id : -1;
                    if (desktopTarget > 0 && !phoneDesktop && !agentShows()) injector.focus(desktopTarget);
                }
            }
        });
    }

    /** A window an agent opens or empties changes the focus on the desktop. A user who is elsewhere keeps the phone's. */
    private boolean agentShows() {
        return OpenInterface.showing() && TaskMover.userElsewhere(ownPackage);
    }

    @Override public void releaseXdesxDisplay(int id) {
        synchronized (appDisplays) {
            if (id==passthroughWindow) endWindowPassthrough();
            macLoginEditors.remove(id);
            if (id == phoneDesktopBlurredEditor) phoneDesktopBlurredEditor = -1;
            if (id == xdesxFullscreenWindow) closeXdesxFullscreen();
            HdmiLaunch returned=returnedHdmiLaunches.remove(id);
            if (returned!=null) returned.closeExcept(-1);
            releaseWindowInput(id);
            windowRecents.close(id);
            xdesxTasks.remove(id);
            VirtualDisplay d = appDisplays.remove(id);
            if (d != null) {
                try {
                    if (phoneImeDisplay == id) phoneImeDisplay = -1;
                    imes.place(id, false);
                    if (xdesxEditor == id) {
                        if (desktopDevices!=null) desktopDevices.keyboardEditor(-1);
                        xdesxEditor = -1;
                        post(() -> {
                            synchronized (appDisplays) {
                                if (xdesxEditor < 0 && xdesxNativeDisplay < 0 && desktopTarget > 0 && !agentShows())
                                    injector.focus(desktopTarget);
                            }
                        });
                    }
                } finally {
                    DisplaySurfaces.close(d);
                }
            }
        }
    }

    private void releaseDisplays() {
        synchronized (appDisplays) {
            if (xdesxFullscreenWindow >= 0) closeXdesxFullscreen();
            closeReturnedHdmiLaunches();
            phoneLoginActive=false;
            macLoginEditors.clear();
            closeDesktopRoute();
            xdesxTasks.clear();
            phoneDesktopBlurredEditor = -1;
            xdesxEditor = -1;
            for (VirtualDisplay d : appDisplays.values()) {
                int id = d.getDisplay().getDisplayId();
                try {
                    windowRecents.close(id);
                    releaseWindowInput(id);
                    imes.place(id, false);
                } catch (RuntimeException e) {
                    Log.w(TAG, "cleaning up display " + id, e);
                }
                try {
                    DisplaySurfaces.close(d);
                } catch (RuntimeException e) {
                    // A failed system call must not strand the other displays.
                    Log.w(TAG, "releasing display " + id, e);
                }
            }
            appDisplays.clear();
        }
    }

    @Override public void sendBack() {
        fromPhone(() -> {
            injector.androidKey(android.view.KeyEvent.KEYCODE_BACK);
            checkTopAfterBack(android.view.KeyEvent.KEYCODE_BACK);
        });
    }

    @Override public void tapKey(final int scan) {
        typed(() -> {
            webKeyboard.key(scan, true);
            webKeyboard.key(scan, false);
        }, () -> {
            injector.key(scan, 1);
            injector.key(scan, 0);
        });
    }

    @Override public void text(final String s) {
        typed(() -> {
            android.view.InputDevice keyboard = InputInjector.physicalKeyboard();
            if (!webKeyboard.types(s, keyboard) && paste(injector, s)) return;
            if (webKeyboard.text(s, keyboard) > 0) message(ShellText.code(ShellText.TEXT_NOT_SENT));
        }, () -> {
            if (!InputInjector.typable(s) && paste(injector, s)) return;
            if (injector.text(s) > 0) message(ShellText.code(ShellText.TEXT_NOT_SENT));
        });
    }

    /** am start is what the prototype was tested with. Windowing mode 1 is full screen. */
    @Override public String startApp(String component, int displayId) {
        if (sessionOver) return OVER;
        int at = component.lastIndexOf('@');
        String user = at < 0 ? "current" : component.substring(at + 1);
        if (at >= 0) component = component.substring(0, at);
        // A launcher reset can move a stale browser task here without a first frame.
        // A native desktop window requests a distinct task on its own virtual display.
        boolean desktopWindow;
        synchronized (appDisplays) {
            VirtualDisplay d = appDisplays.get(displayId);
            desktopWindow = d != null && d.getDisplay().getName().startsWith(AppDisplay.WINDOW_PREFIX);
        }
        if (desktopWindow) {
            // The window an agent's session asked for: the app goes on in it as it is.
            String pkg = component.split("/")[0];
            int from = OpenInterface.waiting(at < 0 ? pkg : pkg + "@" + user);
            if (from >= 0) {
                boolean ok;
                synchronized (appDisplays) { // xdesxWindowFocus must not see the focus in between
                    int front = TaskMover.focusedDisplay();
                    boolean keep = front >= 0 && front != displayId
                            && (xdesxEditor != displayId || TaskMover.userElsewhere(ownPackage));
                    ok = TaskMover.moveWindowTask(from, displayId, pkg, -1) >= 0;
                    // The move takes the keyboard along. It goes back, unless the desktop gave it to the new window.
                    if (keep) TaskMover.refocus(front);
                }
                if (ok) AppDisplay.followWindowOrientation(displayId);
                OpenInterface.moved(ok);
                return ok ? null : "The app could not be moved to the desktop";
            }
        }
        int launchFlags = desktopWindow
                ? Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_MULTIPLE_TASK
                    | Intent.FLAG_ACTIVITY_NO_ANIMATION | Intent.FLAG_ACTIVITY_EXCLUDE_FROM_RECENTS
                : Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED;
        String flags = Integer.toString(launchFlags);
        String[] r=exec(AM_TIMEOUT_MS,"/system/bin/am","start","--user",user,"--display",String.valueOf(displayId),"--windowingMode","1",
                "-a","android.intent.action.MAIN","-c","android.intent.category.LAUNCHER","-f",flags,"-n",component);
        if (r[0] != null) return r[0];
        if (r[1].contains("Error")) return r[1].trim();
        if (desktopWindow) AppDisplay.followWindowOrientation(displayId);
        return null;
    }

    /** How long one `dumpsys window windows` answer is shared: callers ask in bursts and each call is a process. */
    private static final long WINDOW_DUMP_MS = 2500;
    private final Object dumpLock = new Object();
    private String dumpText;
    private long dumpTried;
    private boolean dumping;

    /**
     * The text of `dumpsys window windows`, read once at a time and at most every WINDOW_DUMP_MS: a caller in the
     * middle of someone else's read shares it, one within the window gets the last one. Null when it cannot be read.
     */
    private String windowDump() {
        synchronized (dumpLock) {
            boolean waited = false;
            while (dumping) {
                waited = true;
                try {
                    dumpLock.wait();
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    return null;
                }
            }
            // It waited for the read that was in flight: that answer is the one to share, however long it took
            if (waited) return dumpText;
            long now = SystemClock.elapsedRealtime();
            if (dumpTried > 0 && now - dumpTried < WINDOW_DUMP_MS) return dumpText;
            dumping = true;
            dumpTried = now;
        }
        String[] r = null;
        try {
            r = exec(DUMPSYS_TIMEOUT_MS, "/system/bin/dumpsys", "window", "windows");
        } finally {
            synchronized (dumpLock) {
                dumping = false;
                if (r != null) dumpText = r[0] == null ? r[1] : null;  // a failed read is unknown, not old
                dumpLock.notifyAll();
            }
        }
        return r[0] == null ? r[1] : null;
    }

    @Override public int imeTop(int displayId) {
        String dump = windowDump();
        return dump != null ? WindowDump.imeTop(dump, displayId) : -1;
    }

    @Override public String findPresentation(int displayId) {
        String dump = windowDump();
        return dump != null ? WindowDump.findPresentation(dump, displayId) : null;
    }

    /** Where a notification's activity landed (NOTIFY.md §5): the package in front on the display, best effort. */
    @Override public String topPackage(int displayId) {
        // ownPackage comes with configure/attach; before that there is nothing to look for xdesx among
        return ownPackage != null ? TaskMover.topPackage(displayId, ownPackage) : null;
    }

    /** Returns {error or null, output}. */
    static String[] exec(long timeoutMs, String... argv) {
        try {
            final Process p = new ProcessBuilder(argv).redirectErrorStream(true).start();
            Thread watchdog = new Thread(() -> {
                try {
                    if (!p.waitFor(timeoutMs, TimeUnit.MILLISECONDS)) p.destroyForcibly();
                } catch (InterruptedException ignored) { }
            });
            watchdog.setDaemon(true);
            watchdog.start();
            StringBuilder out = new StringBuilder();
            try (BufferedReader in = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                String line;
                while ((line = in.readLine()) != null) out.append(line).append('\n');
            }
            int code = p.waitFor();
            return new String[]{code == 0 ? null : argv[0] + " exit " + code + ": " + out, out.toString()};
        } catch (Exception e) {
            return new String[]{e.toString(), ""};
        }
    }

    @Override public int restartResizedApp(String pkg,int user,boolean confirmed) {
        if(user<0 || pkg==null || !pkg.matches("[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z0-9_]+)+") ||
                pkg.equals("io.github.n2ray.xdesx")) return -1;
        try {
            if(!confirmed){
                Object atm=TaskMover.taskManager();
                for(Object item:TaskMover.recentTasks(atm,user)){
                    android.app.TaskInfo t=(android.app.TaskInfo)item;
                    if(item.getClass().getField("userId").getInt(item)!=user || !t.isRunning) continue;
                    if((t.baseIntent!=null && t.baseIntent.getComponent()!=null &&
                        pkg.equals(t.baseIntent.getComponent().getPackageName())) || TaskMover.belongsTo(item,pkg)) return 1;
                }
                for(Object root:(java.util.List<?>)atm.getClass().getMethod("getAllRootTaskInfos").invoke(atm)){
                    if(root.getClass().getField("userId").getInt(root)!=user) continue;
                    if(TaskMover.belongsTo(root,pkg)) return 1;
                    String[] children=(String[])root.getClass().getField("childTaskNames").get(root);
                    if(children!=null) for(String child:children)
                        if(child!=null && (child.equals(pkg) || child.startsWith(pkg+"/"))) return 1;
                }
            }
            return exec(5000,"/system/bin/am","force-stop","--user",String.valueOf(user),pkg)[0]==null?0:-1;
        } catch(ReflectiveOperationException | RuntimeException e){Log.w("Xdesx","check open tasks",e);return -1;}
    }

    @Override public boolean selectDesktopIme(String id) {
        if (id == null || android.content.ComponentName.unflattenFromString(id) == null || id.startsWith("-")) return false;
        String[] enabled = exec(3000, "/system/bin/ime", "list", "-s");
        if (enabled[0] != null || !java.util.Arrays.asList(enabled[1].split("\\R")).contains(id)) return false;
        return exec(3000, "/system/bin/ime", "set", id)[0] == null;
    }

    @Override public void setApp(final String pkg) {
        packageName = pkg;
        inSession = false;
        post(() -> {
            // Everything held belongs to the old app and its input method
            injector.releaseAll();
            injector.hoverExit();
            injector.setTouchMode(false);  // the app side sets what the new app remembers right after this
            injector.setProfile(AppInputProfile.forPackage(pkg));
            EvdevReader r;
            synchronized (this) {
                r = reader;
            }
            if (r != null && r.isGrabbed()) {
                injector.take();
                injector.clearModifiers();
            } else {
                injector.focus(injector.displayId());
            }
            // The new app may still take a moment to get focus, so look again before the next key
            focusStale = true;
        });
    }

    @Override public void setTouchMode(final boolean on) {
        post(() -> injector.setTouchMode(on));
    }

    @Override public void setWatchSession(boolean watch) {
        if (sessionOver) return;
        watchSession = watch;
        startSessionWatcher();
    }

    @Override public void setEnabled(boolean on) {
        if (sessionOver) return;
        enabled = on;
        applyHotkey();
        // A Termux desktop takes the display: nothing the app had held, from the phone or the hotkey, may stay down
        if (!on) post(() -> injector.releaseAll());
    }

    @Override public void setHotkeyAllowed(boolean allowed) {
        if (sessionOver) return;
        hotkeyAllowed = allowed;
        applyHotkey();
    }

    private void applyHotkey() {
        EvdevReader r;
        synchronized (this) {
            r = reader;
        }
        if (r != null) r.setHotkeyEnabled(enabled && hotkeyAllowed);
    }

    @Override public String setAudioOutput(int type, String address) {
        if (sessionOver) return OVER;
        return type < 0 ? audio.clear(true) : audio.set(type, address);
    }

    /** Ask once a second whether the current app is in a session, see AppInputProfile. Only for apps that need it. */
    private synchronized void startSessionWatcher() {
        if (sessionWatcher != null) return;
        sessionWatcher = new Thread(() -> {
            while (!sessionOver) {
                boolean now = false;
                String pkg = packageName;
                if (enabled && watchSession && pkg != null && AppInputProfile.forPackage(pkg).keepScreenOnMeansRemoteCursor) {
                    String dump = windowDump();
                    // When the answer is unknown, show the cursor: too many is better than none
                    now = dump != null && WindowDump.hasKeepScreenOn(dump, pkg, displayId);
                }
                if (now != inSession) {
                    inSession = now;
                    IInjectorListener l = listener;
                    try {
                        if (l != null) l.onAppInSession(now);
                    } catch (RemoteException ignored) { }
                }
                try {
                    Thread.sleep(SESSION_POLL_MS);
                } catch (InterruptedException e) {
                    return;
                }
            }
        }, "xdesk-session-watch");
        sessionWatcher.setDaemon(true);
        sessionWatcher.start();
    }

    private MacKeyboard macKeys;

    @Override public synchronized void macKeyboard(IMacKeyboard target) {
        if (macKeys != null) {
            macKeys.finish();
            macKeys = null;
        }
        if (target != null && !sessionOver && linked) {
            macKeys = new MacKeyboard(target);
            macKeys.start();
        } else if (target != null) {
            // Never silently: the desktop would believe it has the keyboard, and not ask again
            Log.w(TAG, "keyboard request refused: over=" + sessionOver + " linked=" + linked);
            try { target.reset(); } catch (RemoteException ignored) { }
        }
    }

    @Override public void shutdown() {
        synchronized (appDisplays) {
            sessionOver = true;
        }
        macKeyboard(null);
        releaseDisplays();
        EvdevReader r;
        synchronized (this) {
            r = reader;
            reader = null;
        }
        if (r != null) {
            r.setGrabbed(false);
            r.shutdown();
        }
        String left = audio.clear(false);
        if (left != null) Log.w(TAG, "audio route not cleared: " + left);
        output.stop();
        imes.restoreAll();
        density.clearOurs();
        panels.clearOurs();
        closeWebKeyboard();
        gamepad.close();
        pointer.release();
        coverMute.restore();
        enabled = false;
        listener = null;
        ShellClipboard c = clipboard;
        if (c != null) c.unwatch();
        giveClipboardBack();
        stopSessionWatcher();
        if (injector == null) return;
        enqueue(injector::releaseAll);
        worker.shutdown();
        try {
            worker.awaitTermination(SHUTDOWN_TIMEOUT_MS, TimeUnit.MILLISECONDS);
        } catch (InterruptedException ignored) { }
    }

    private synchronized void stopSessionWatcher() {
        if (sessionWatcher != null) sessionWatcher.interrupt();
    }

    @Override public boolean pointerLayer(android.graphics.Bitmap image, int offsetX, int offsetY, boolean visible, int x, int y) {
        if (sessionOver || displayId < 0) return false;
        return pointer.set(displayId, image, offsetX, offsetY, visible, x, y);
    }

    @Override public void muteApps(final boolean on) {
        if (sessionOver) return;
        final int d = displayId;
        final String own = ownPackage;
        // appops is a process per call: off the binder thread, in order
        new Thread(() -> {
            if (on && d >= 0 && own != null) coverMute.mute(TaskMover.packagesOn(d, own));
            else coverMute.restore();
        }, "xdesk-cover-mute").start();
    }

    @Override public void pointerAt(int x, int y) {
        pointer.moveTo(x, y);
    }

    /** From Shizuku when it removes the service. Nothing calls this in ShellServer, but it stays only the end of a session. */
    @Override public void destroy() {
        shutdown();
        if (onlyUid == NO_UID) System.exit(0);
    }
}
