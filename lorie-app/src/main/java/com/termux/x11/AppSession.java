package com.termux.x11;

import android.app.ActivityOptions;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.LauncherApps;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Point;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.RemoteException;
import android.os.SystemClock;
import android.util.Log;
import android.view.Display;
import android.view.Surface;
import com.termux.x11.app.R;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import rikka.shizuku.Shizuku;

/**
 * An Android app on the external display: the injector process, the cursor and the display it is on. Lives in the
 * process like DesktopSession, so rebuilding the UI does not affect it. Touches nothing of a Termux desktop.
 */
final class AppSession {
    interface Listener {
        /** Shizuku or the built-in server appeared, went away or changed state, or Shizuku answered the permission request. */
        void onInjectorSourceChanged();
        void onAppStarted();
        void onAppFailed(String message);
        /** Forwarding, connection or display changed, redraw the status. */
        void onAppStateChanged();
        void onAppMessage(String message);
        /** 外接屏上不再有我们放的应用了（关闭了，或者按 Back 退出了）：该让用户选一个。 */
        void onAppGone();
    }

    static final int SHIZUKU_READY = 0, SHIZUKU_NOT_INSTALLED = 1, SHIZUKU_NOT_RUNNING = 2, SHIZUKU_NO_PERMISSION = 3, SHIZUKU_TOO_OLD = 4;
    static final String SHIZUKU_PACKAGE = "moe.shizuku.privileged.api";

    private static final String TAG = "xdesx";
    static final int FULLSCREEN_FOLLOW = 0, FULLSCREEN_ON = 1, FULLSCREEN_OFF = 2;
    /** In fullscreenPrefs: what xdesx set in the system for a package. */
    private static final String APPLIED = "applied_";
    private static final int PERMISSION_REQUEST = 47131;
    /** Shizuku's first version with user services. */
    private static final int SHIZUKU_MIN_VERSION = 10;
    private static final long BIND_TIMEOUT_MS = 15000;
    private static final long TOUCH_CURSOR_HIDE_MS = 2000;
    private static final long REBIND_DELAY_MS = 2000;
    private static final int WINDOWING_MODE_FULLSCREEN = 1;

    private static AppSession instance;

    /**
     * The phone's clipboard text as the injector (the shell user) reads it, or null without one: Android lets only
     * the focused app read it, and while an Android app is in front that is not xdesx (MacClient's clipboard).
     * Blocking: off the UI thread.
     */
    String clipboardText() {
        IInjector i = injector;
        if (i == null) return null;
        try {
            return i.clipboardText();
        } catch (RemoteException | RuntimeException e) {
            return null;
        }
    }

    /** The phone's clipboard set as the shell user; false without an injector. Blocking: off the UI thread. */
    boolean setClipboardText(String text) {
        IInjector i = injector;
        if (i == null) return false;
        try {
            i.setClipboardText(text);
            return true;
        } catch (RemoteException | RuntimeException e) {
            return false;
        }
    }

    static synchronized AppSession get(Context c) {
        if (instance == null) instance = new AppSession((android.app.Application)c.getApplicationContext());
        return instance;
    }

    private final android.app.Application context;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final CursorOverlay cursor;
    private final CursorPolicy cursorPolicy = new CursorPolicy();
    private final TouchDots touchDots;
    private final AudioRoute audioRoute;
    /** 接管过键鼠又切去了 Termux 桌面：切回来时接着接管。用户没要过就不会自己接管。 */
    private boolean forwardOnReturn;
    private boolean alwaysShowCursor;
    /** Termux 桌面也要靠注入服务选声音输出：只为这个连上，不读键鼠。 */
    private boolean audioBinding;
    private int lastCursorX, lastCursorY;
    /** 切去 Termux 桌面时应用的任务留在了外接屏上。 */
    private boolean appBehindDesktop;
    private boolean stopping;
    /** 外接屏的界面大小：按物理显示器记住，显示器的 id 插拔后会变。 */
    private final android.content.SharedPreferences densities;
    private volatile String densityKey;
    private volatile int defaultDensity;
    /** 每个应用自己的界面大小，没有就跟随上面的默认值。 */
    private final android.content.SharedPreferences appDensities;
    /** Displays, by density key, where xdesx forced a density that may still be set, see clearLeftDensities. */
    private final android.content.SharedPreferences forcedDensities;
    /** Displays, by density key, xdesx showed on their whole panel (PanelFit). */
    private final android.content.SharedPreferences fittedPanels;
    private final android.content.SharedPreferences fullscreenPrefs;
    /** The injector's last source across processes: a Shizuku user whose binder is not here yet is waiting, not lost. */
    private final android.content.SharedPreferences sourcePrefs;
    private static final String PREFS_SOURCE = "injector_source", PREF_ON_SHIZUKU = "on_shizuku";
    private final Object densityLock = new Object();
    /** 我们现在设在外接屏上的值。0 是没设。-1 是不知道：注入服务死了，它设的值可能还留着。 */
    private int appliedDensity;
    /** 像平板 / 像电脑, per package (INPUT.md §4): kept in InputModes, which the Router reads. */
    private final InputModes touchModes;
    private Listener listener;
    private final List<Runnable> sourceObservers = new ArrayList<>();
    private boolean active, forwarding, started;
    /** Counts start and stop, so that work from a session that has ended since does nothing, see current. */
    private volatile int generation;
    private int deviceCount;
    private AppCatalog.App app;
    private Display display;
    private float mouseSpeed = 1f;
    private volatile IInjector injector;
    private Shizuku.UserServiceArgs args;
    /** Without Shizuku the injector comes from here. */
    private final ShellActivation shell;
    /** Where the current or last injector came from. */
    private boolean viaShell;
    /**
     * 安卓应用在车机上：Android Auto 给 CarActivity 的显示器不让别的应用上去，所以跑在注入服务建的显示器上（AppDisplay），
     * 画面进 CarActivity 的 SurfaceView。这个显示器跟着注入服务走，切去桌面时也留着。
     */
    private boolean onCar;
    /** 下面三个和 carSurface 由 carLock 保护：建显示器在后台线程，Surface 来去在主线程。 */
    private int carDisplayId = Display.INVALID_DISPLAY;
    private int carWidth, carHeight, carDpi;
    private Surface carSurface;
    private final Object carLock = new Object();
    /** A browser's pointer is on top, so the display's cursor stays hidden. Main thread. */
    private volatile boolean webPointer;
    /**
     * The remote pointer belongs to an Android receiver (WirelessDisplay.receiverHidesPointer): it hides its own
     * pointer when the picture has a cursor, so our arrow stays and follows its absolute placements.
     */
    private volatile boolean remoteHidesPointer;
    /**
     * Android Auto encodes about 30 frames a second. At 60 the apps' display keeps feeding it more, unevenly: the picture
     * stuttered as soon as a finger moved, and the encoder fell to about 10 (measured with a browser playing video).
     */
    static final float CAR_REFRESH_HZ = 30f;

    private final CarActivity.AppScreen carScreen = new CarActivity.AppScreen() {
        @Override public void onSurface(Surface s) {
            attachCarSurface(s);
        }
        @Override public void onTouch(int action, int[] ids, float[] x, float[] y) {
            IInjector i = injector;
            try {
                if (active && onCar && i != null) i.screenTouch(action, ids, x, y);
            } catch (RemoteException ignored) { }
        }
    };

    private final IInjectorListener.Stub fromInjector = new IInjectorListener.Stub() {
        @Override public void onCursor(final int x, final int y) {
            usedPointer();
            ui.post(() -> {
                if (!active) return;
                lastCursorX = x;
                lastCursorY = y;
                cursorPolicy.moved(y);
                pointerAtHeight(y, true);
                pointerAtCorner(x, y, true);
                pointerPlaced(x, y);
                // Only what a computer does not place comes here: a touchpad or a mouse on the phone
                webPointer = false;
                cursor.followed(x, y);
                updateCursor();
                scheduleCursorHide();
            });
        }
        @Override public void onEdgePush(final int edge, final int dx, final int dy, final boolean held,
                                         final int x, final int y, final boolean left) {
            ui.post(() -> {
                if (!active) return;
                EdgeListener dock = bottomEdge, corner = cornerEdge;
                if (edge == EdgePush.BOTTOM) {
                    // The Dock's rule, byte for byte: its leave is the one (0, -1) it always knew
                    if (dock != null) dock.pushed(edge, left ? 0 : dx, left ? -1 : dy, held);
                    return;
                }
                // TOP and RIGHT are the notification centre's corner: only pushes inside its 48 shell dp count
                // (NOTIFY.md §4.1), so the rest of those edges is the content's own. Leaving the corner needs no
                // signal here: the corner state clearing (atEdge false) forgets the rule.
                if (corner != null && !left && cornerEdgeAt(x, y) != 0) corner.pushed(edge, dx, dy, held);
            });
        }
        @Override public void onClipboard(String text) {
            ShareHub.get(context).phone(text);
        }
        @Override public void onReturnToWindow(int window) {}
        @Override public void onFullscreenSecure(int window, boolean secure) {}
        @Override public void onGameMode(final boolean on) {
            ui.post(() -> {
                gameMode = on;
                // The app draws its own (or none): xdesx's cursor goes, it comes back with the next move after
                if (on) cursor.hide();
                if (listener != null) listener.onAppStateChanged();
            });
        }
        @Override public void onForwarding(final boolean on, final int devices) {
            ui.post(() -> {
                forwarding = on;
                deviceCount = devices;
                // Input went back to the phone. The phone's touchpad brings the cursor back when it is used.
                if (!on) cursor.hide();
                if (listener != null) listener.onAppStateChanged();
            });
        }
        @Override public void onMessage(final String message) {
            ui.post(() -> {
                if (listener != null) listener.onAppMessage(ShellText.localize(context, message));
            });
        }
        @Override public void onAppInSession(final boolean inSession) {
            ui.post(() -> {
                cursorPolicy.setInSession(inSession);
                updateCursor();
            });
        }
        @Override public void onTopApp(final String pkg) {
            ui.post(() -> topAppChanged(pkg));
        }
        @Override public void onFingers(final float[] x, final float[] y) {
            ui.post(() -> {
                if (!active) return;
                // Overlay windows of one app add up over a point, and together they would block touches
                if (x.length > 0) cursor.hide();
                touchDots.show(x, y);
            });
        }
        @Override public void onButtonUp() {
            ui.post(() -> {
                cursorPolicy.buttonUp(SystemClock.uptimeMillis());
                updateCursor();
                // 点按时让人看到点在哪
                // Not while a computer places the pointer and shows its own (webPointer), nor in game passthrough
                if (active && app != null && touchModeFor(app) && !webPointer && !gameMode) {
                    cursor.moveTo(lastCursorX, lastCursorY);
                    scheduleCursorHide();
                }
            });
        }
    };

    private final ServiceConnection connection = new ServiceConnection() {
        @Override public void onServiceConnected(ComponentName name, IBinder binder) {
            ui.removeCallbacks(bindTimeout);
            boolean audioOnly = !active && audioBinding;
            audioBinding = false;
            if ((!active && !audioOnly) || binder == null || !binder.pingBinder()) return;
            final IInjector i = IInjector.Stub.asInterface(binder);
            injector = i;
            // The injector draws the pointer as its own layer when it can (PointerLayer); else the window as before
            cursor.setRemote(new CursorOverlay.Remote() {
                @Override public boolean set(android.graphics.Bitmap image, int offsetX, int offsetY, boolean visible, int x, int y) {
                    if (injector != i) return false;
                    try {
                        return i.pointerLayer(image, offsetX, offsetY, visible, x, y);
                    } catch (RemoteException | RuntimeException e) {
                        return false;
                    }
                }

                @Override public void at(int x, int y) {
                    try {
                        i.pointerAt(x, y);
                    } catch (RemoteException | RuntimeException ignored) { }
                }
            });
            // The phone's clipboard for every device (ShareHub): told of each change, and what it holds now
            new Thread(() -> {
                try {
                    boolean watched = i.watchClipboard(true);
                    if (!watched) Log.i(TAG, "clipboard: no watch, only while xdesx has the focus");
                    ShareHub.get(context).phone(i.clipboardText());
                } catch (RemoteException | RuntimeException e) {
                    Log.w(TAG, "clipboard watch", e);
                }
            }, "xdesk-clipboard-watch").start();
            if (audioOnly) {
                new Thread(() -> {
                    try {
                        i.attach(fromInjector, context.getPackageName());
                        i.setEnabled(false);
                        ui.post(() -> {
                            if (injector == i) {
                                audioRoute.attachInjector(i);
                                if (macKeyboard != null) macKeyboard(macKeyboard);
                            }
                        });
                        clearLeftDensities(i, Display.INVALID_DISPLAY);
                        applyDesktopDensity(i);
                    } catch (RemoteException e) {
                        Log.w(TAG, "audio only", e);
                    }
                }, "xdesk-audio-connect").start();
            } else {
                final int gen = generation;
                new Thread(() -> prepare(gen), "xdesk-app-start").start();
            }
        }
        @Override public void onServiceDisconnected(ComponentName name) {
            lostInjector();
        }
    };

    private final Runnable cursorTimer = this::updateCursor;
    private final Runnable cursorHide = this::hideTouchCursor;

    private final Runnable rebind = this::rebindInjector;

    private final Runnable bindTimeout = () -> fail(text(viaShell ? R.string.xd_app_no_answer : R.string.xd_app_shizuku_no_start));

    private final InputSink input = new InputSink() {
        @Override public io.github.n2ray.xdesx.input.Caps caps() {
            return io.github.n2ray.xdesx.input.Caps.ANDROID_APP;
        }
        @Override public void pointerGone() {
            webPointer = false;
        }
        @Override public void touches(int action, int[] ids, float[] fx, float[] fy) {
            IInjector i = injector;
            if (!active || i == null) return;
            // The fingers are where they are on the display, as the car's are (screenTouch): a game takes them all
            float[] x = new float[ids.length], y = new float[ids.length];
            for (int k = 0; k < ids.length; k++) {
                x[k] = fx[k] * (pointerWidth - 1);
                y[k] = fy[k] * (cursorPolicy.height() - 1);
            }
            try {
                i.screenTouch(action, ids, x, y);
            } catch (RemoteException ignored) { }
        }

        @Override public void moveToFraction(float x, float y) {
            usedPointer();
            // Placed, not moved: nothing can be pushed beyond the edge, so resting there is all there is to notice
            pointerAtHeight(y * cursorPolicy.height(), false);
            final int px = Math.round(x * (pointerWidth - 1)), py = Math.round(y * (cursorPolicy.height() - 1));
            pointerAtCorner(px, py, false);
            EdgeListener l = bottomEdge;
            if (l != null && l.wantsPlace()) {
                ui.post(() -> pointerPlaced(px, py));
            }
            if (remoteHidesPointer) {
                // The receiver hides its own pointer for Android content (INPUT_MODE 0): our arrow is the only
                // cursor there, so it moves to the placed point instead of hiding, as for a relative move
                webPointer = false;
                ui.post(() -> {
                    if (!active) return;
                    cursorPolicy.moved(py);
                    cursor.moveTo(px, py);
                    updateCursor();
                    scheduleCursorHide();
                });
            } else {
                // May be on the network thread, and the overlay is a window
                if (!webPointer) ui.post(cursor::hide);
                webPointer = true;
            }
            IInjector i = injector;
            try {
                if (i != null) i.moveToFraction(x, y);
            } catch (RemoteException ignored) { }
        }
        @Override public void move(int dx, int dy) {
            usedPointer();
            webPointer = false;
            IInjector i = injector;
            try {
                if (i != null) i.move(dx, dy);
            } catch (RemoteException ignored) { }
        }
        @Override public void button(int button, boolean down) {
            IInjector i = injector;
            try {
                if (i != null) i.button(button, down);
            } catch (RemoteException ignored) { }
        }
        @Override public void click(int button) {
            button(button, true);
            button(button, false);
        }
        @Override public void scroll(int dy, int dx) {
            usedPointer();
            IInjector i = injector;
            try {
                if (i != null) i.scroll(dy, dx);
            } catch (RemoteException ignored) { }
        }
        @Override public void key(int scan, boolean down) {
            IInjector i = injector;
            try {
                if (i != null) i.key(scan, down);
            } catch (RemoteException ignored) { }
        }
        @Override public void tapKey(int scan) {
            IInjector i = injector;
            try {
                if (i != null) i.tapKey(scan);
            } catch (RemoteException ignored) { }
        }
        @Override public void text(String s) {
            IInjector i = injector;
            try {
                if (i != null) i.text(s);
            } catch (RemoteException ignored) { }
        }
    };

    private AppSession(android.app.Application c) {
        context = c;
        cursor = new CursorOverlay(c);
        touchDots = new TouchDots(c);
        audioRoute = AudioRoute.get(c);
        touchModes = InputModes.get(c);
        densities = c.getSharedPreferences("display_density", Context.MODE_PRIVATE);
        appDensities = c.getSharedPreferences("app_density", Context.MODE_PRIVATE);
        forcedDensities = c.getSharedPreferences("density_forced", Context.MODE_PRIVATE);
        fittedPanels = c.getSharedPreferences("panel_fitted", Context.MODE_PRIVATE);
        fullscreenPrefs = c.getSharedPreferences("app_fullscreen", Context.MODE_PRIVATE);
        sourcePrefs = c.getSharedPreferences(PREFS_SOURCE, Context.MODE_PRIVATE);
        shell = ShellActivation.get(c);
        shell.setListener(this::sourceChanged);
        CarActivity.setAppScreen(carScreen);
        Shizuku.addBinderReceivedListenerSticky(this::sourceChanged);
        Shizuku.addBinderDeadListener(this::sourceChanged);
        Shizuku.addRequestPermissionResultListener((code, result) -> {
            if (code == PERMISSION_REQUEST) sourceChanged();
        });
    }

    private String text(int id, Object... args) {
        return context.getString(id, args);
    }

    private void hideTouchCursor() {
        cursor.hide();
    }

    /** 触控模式下光标不动一会就藏起来，下次移动再出现。 */
    private void scheduleCursorHide() {
        ui.removeCallbacks(cursorHide);
        if (active && app != null && touchModeFor(app)) ui.postDelayed(cursorHide, TOUCH_CURSOR_HIDE_MS);
    }

    private void updateCursor() {
        boolean touch = active && app != null && touchModeFor(app);
        cursor.setTouchStyle(touch);
        if (!touch) ui.removeCallbacks(cursorHide);  // 只有触控模式才会自己藏起来
        long now = SystemClock.uptimeMillis();
        cursor.setFaint(!cursorPolicy.fullCursor(now));
        ui.removeCallbacks(cursorTimer);
        long next = cursorPolicy.nextChange(now);
        if (next >= 0) ui.postDelayed(cursorTimer, next + 1);
    }

    private void sourceChanged() {
        ui.post(() -> {
            if (listener != null) listener.onInjectorSourceChanged();
            for (Runnable observer : new ArrayList<>(sourceObservers)) observer.run();
        });
    }

    // A display controller can observe activation without replacing the app-session owner.
    void addSourceObserver(Runnable observer) { sourceObservers.add(observer); }
    void removeSourceObserver(Runnable observer) { sourceObservers.remove(observer); }

    void setListener(Listener l) {
        listener = l;
    }

    boolean isActive() { return active; }
    /** 注入服务为车机上的应用建的显示器，没有是 INVALID_DISPLAY。 */
    int appDisplayId() {
        synchronized (carLock) {
            return carDisplayId;
        }
    }
    /** 应用跑在车机上（在注入服务建的显示器上）。 */
    boolean isOnCar() { return active && onCar; }
    /** Started and receiving input. */
    boolean isStarted() { return started; }
    /** 桌面窗口没了，外接屏上露出留在后面的应用：接着用它。没有这样的应用返回 false。 */
    boolean resumeApp(Display d, float speed, boolean alwaysShow) {
        if (active || !appBehindDesktop || app == null || injector == null) return false;
        start(app, d, speed, alwaysShow);
        return true;
    }

    /** 外接屏上有 xdesx 放上去的应用。 */
    boolean hasAppOnDisplay() { return (active && started) || appBehindDesktop; }
    /** 上一个注入服务还在结束。 */
    boolean isStopping() { return stopping; }
    boolean isForwarding() { return forwarding; }
    /** Game passthrough (GAMING.md): the app has the real keyboard and mouse, xdesx only hears Ctrl+Alt+G. */
    boolean isGameMode() { return gameMode && active; }

    /** Game passthrough on or off; on only works while the keys and mouse are on the external screen. */
    void setGameMode(boolean on) {
        IInjector i = injector;
        try {
            if (i != null) i.setGameMode(on);
        } catch (RemoteException ignored) { }
    }

    private volatile boolean gameMode;
    boolean hasInjector() { return injector != null; }
    boolean hasDisplay() { return display != null; }
    int deviceCount() { return deviceCount; }
    String label() { return app != null ? app.label : ""; }
    /** 正在外接屏上的应用。 */
    AppCatalog.App app() { return active ? app : null; }
    InputSink input() { return input; }
    void raiseCursor() { cursor.raise(); }
    /** The wireless receiver hides its own pointer when the picture has a cursor: our arrow follows its placements. */
    void setRemoteHidesPointer(boolean on) {
        remoteHidesPointer = on;
    }

    interface EdgeListener {
        /**
         * @param edge EdgePush.BOTTOM, TOP or RIGHT: the pointer is at this edge of the screen now
         * @param pushable the pointer is moved by relative moves the injector clamps (the phone's touchpad, a mouse
         *     grabbed for the app): pushes against the edge are reported (pushed), and resting there means nothing
         */
        void atEdge(int edge, boolean at, boolean pushable);
        /** A move asked for while the pointer was at an edge already (InputInjector.CursorListener.onEdgePush). */
        void pushed(int edge, int dx, int dy, boolean held);
        /** Whether anything is on the screen that needs to know where the pointer is. */
        boolean wantsPlace();
        void placed(int x, int y);
        /** The pointer came into the top-right corner's rest box, or left it (NotifyCorner). */
        default void cornerRest(boolean in) { }
        /** Whether a place in pixels of the screen is in that box. */
        default boolean inRestBox(int x, int y) { return false; }
    }

    private static final int BOTTOM_EDGE_PX = 4;
    /** NOTIFY.md §4.1: the corner is this much of the right edge's top and the top edge's right, in shell dp. */
    private static final int CORNER_DP = 48;
    private volatile EdgeListener bottomEdge, cornerEdge;
    private volatile boolean pointerAtBottom;
    private volatile int pointerAtCorner;
    private boolean pointerResting;
    private volatile int pointerWidth;

    private void pointerPlaced(int x, int y) {
        EdgeListener dock = bottomEdge, corner = cornerEdge;
        if (dock != null && dock.wantsPlace()) dock.placed(x, y);
        if (corner != null && corner.wantsPlace()) corner.placed(x, y);
    }

    void setBottomEdgeListener(EdgeListener l) {
        bottomEdge = l;
    }

    private volatile Runnable pointerUse;

    /** Told of every move and scroll of the pointer over the apps, on whatever thread it comes. */
    void setPointerUseListener(Runnable r) {
        pointerUse = r;
    }

    private void usedPointer() {
        Runnable r = pointerUse;
        if (r != null) r.run();
    }

    /** The notification centre's corner over an Android app (NOTIFY.md §4.1): the injector reports its pushes. */
    void setCornerEdgeListener(EdgeListener l) {
        cornerEdge = l;
    }

    private void pointerAtHeight(float y, final boolean pushable) {
        boolean at = y >= cursorPolicy.height() - BOTTOM_EDGE_PX;
        if (at == pointerAtBottom) return;
        pointerAtBottom = at;
        ui.post(() -> {
            EdgeListener l = bottomEdge;
            if (l != null) l.atEdge(EdgePush.BOTTOM, at, pushable);
        });
    }

    /** On an edge inside the top-right corner's 48 shell dp: RIGHT on the right edge, TOP on the top edge. */
    private void pointerAtCorner(int x, int y, boolean pushable) {
        final boolean push = pushable;
        // From any thread (the injector's, a browser's): the corner and the shell's factor are read on the main one
        ui.post(() -> {
            EdgeListener l = cornerEdge;
            // Resting in the very corner is reported (NotifyCorner), a mouse's or the touchpad's pointer
            boolean rest = push && l != null && l.inRestBox(x, y);
            if (rest != pointerResting) {
                pointerResting = rest;
                if (l != null) l.cornerRest(rest);
            }
            int edge = cornerEdgeAt(x, y);
            if (edge == pointerAtCorner) return;
            pointerAtCorner = edge;
            if (l != null) l.atEdge(edge, edge != 0, push);
        });
    }

    /** Main thread. */
    private int cornerEdgeAt(int x, int y) {
        Display d = display;
        if (d == null) return 0;
        int corner = Math.max(1, Math.round(CORNER_DP * Sizing.shell(context, d).density));
        return NotifyCorner.edge(x, y, pointerWidth, cursorPolicy.height(), corner, false);
    }

    /** Where the input method begins, -1 while it is not showing. Blocks. */
    int imeTop(int display) {
        IInjector i = injector;
        try {
            return i != null ? i.imeTop(display) : -1;
        } catch (RemoteException e) {
            return -1;
        }
    }

    /** The package in front on this display (NOTIFY.md §5: where a notification's activity landed), null when unknown. */
    String topPackage(Display d) {
        IInjector i = injector;
        if (i == null || d == null) return null;
        try {
            return i.topPackage(d.getDisplayId());
        } catch (RemoteException e) {
            return null;
        }
    }
    ShellActivation shell() { return shell; }
    /** The current or last injector came from the built-in server, not Shizuku. */
    boolean usesShell() { return viaShell; }
    /** One of the two sources can give an injector right now. */
    boolean injectorReady() { return shell.isRunning() || shizukuState() == SHIZUKU_READY; }

    /**
     * Shizuku is installed and was this app's injector before, but its binder has not arrived in this process yet:
     * a wait, not a lost permission.
     */
    boolean shizukuArriving() {
        if (!installed()) return false;
        // Was on Shizuku before: it is remembered, or the built-in server has no key, so nothing else could have given
        // the injector that was on
        if (!previouslyUsedShizuku() && shell.hasKey()) return false;
        try {
            return !Shizuku.pingBinder();
        } catch (RuntimeException e) {
            return true;
        }
    }

    boolean previouslyUsedShizuku() { return sourcePrefs.getBoolean(PREF_ON_SHIZUKU, false); }

    /** xdesx came to the front: with Shizuku there is nothing to do, otherwise start the built-in server if it can be. */
    void activateIfPaired() {
        if (shizukuState() != SHIZUKU_READY) shell.retry();
    }

    int shizukuState() {
        try {
            if (!Shizuku.pingBinder()) return installed() ? SHIZUKU_NOT_RUNNING : SHIZUKU_NOT_INSTALLED;
            if (Shizuku.isPreV11() || Shizuku.getVersion() < SHIZUKU_MIN_VERSION) return SHIZUKU_TOO_OLD;
            return Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED ? SHIZUKU_READY : SHIZUKU_NO_PERMISSION;
        } catch (RuntimeException e) {
            Log.w(TAG, "Shizuku state", e);
            return SHIZUKU_NOT_RUNNING;
        }
    }

    boolean shizukuInstalled() {
        return installed();
    }

    private boolean installed() {
        try {
            context.getPackageManager().getPackageInfo(SHIZUKU_PACKAGE, 0);
            return true;
        } catch (PackageManager.NameNotFoundException e) {
            return false;
        }
    }

    void requestPermission() {
        Shizuku.requestPermission(PERMISSION_REQUEST);
    }

    /** True when the user chose "deny and don't ask again" and Shizuku will not show a dialog any more. */
    boolean permissionDeniedForGood() {
        try {
            return Shizuku.shouldShowRequestPermissionRationale();
        } catch (RuntimeException e) {
            return false;
        }
    }

    private static int[] logicalSize(Display d) {
        Point p = new Point();
        d.getRealSize(p);
        return new int[]{p.x, p.y};
    }

    /** Start the injector, then the app. Answers on the listener. */
    void start(AppCatalog.App a, Display d, float speed, boolean alwaysShow) {
        generation++;
        active = true;
        started = false;
        forwarding = false;
        appBehindDesktop = false;
        app = a;
        onCar = TargetDisplay.isCar(d);
        display = onCar ? toCar(d) : d;
        mouseSpeed = speed;
        alwaysShowCursor = alwaysShow;
        cursorPolicy.setProfile(AppInputProfile.forPackage(a.packageName));
        cursorPolicy.setAlwaysShow(alwaysShow);
        if (display != null) attachOverlays(display);
        updateCursor();
        if (injector == null) audioRoute.setPending(true);
        Intent keepAlive = new Intent(context, DesktopService.class).putExtra(DesktopService.EXTRA_TITLE, text(R.string.xd_app_running_title, a.label));
        context.startForegroundService(keepAlive);
        if (injector != null) {
            // 从 Termux 桌面切回来，注入服务一直留着，不用再等它启动
            final int gen = generation;
            new Thread(() -> prepare(gen), "xdesk-app-start").start();
            return;
        }
        ui.postDelayed(bindTimeout, BIND_TIMEOUT_MS);
        try {
            connectInjector();
        } catch (RuntimeException e) {
            fail(text(R.string.xd_app_cannot_start_injector, e.getMessage()));
        }
    }

    private void attachOverlays(Display d) {
        // A new display starts with the pointer at no edge: a placed pointer resting at the bottom again must be news
        pointerAtBottom = false;
        pointerAtCorner = 0;
        pointerResting = false;
        cursorPolicy.setHeight(logicalSize(d)[1]);
        pointerWidth = logicalSize(d)[0];
        cursor.attach(d);
        touchDots.attach(d);
    }

    /**
     * 车机上：CarActivity 改为显示应用的显示器，放到车机屏最前面（桌面窗口可能在它上面）。
     * @return 已经建好的那个显示器，还没有时是 null，prepare 里再建，大小和 dpi 跟车机屏一样
     */
    private Display toCar(Display car) {
        int id;
        synchronized (carLock) {
            if (carDisplayId == Display.INVALID_DISPLAY) {
                int[] size = logicalSize(car);
                android.util.DisplayMetrics m = new android.util.DisplayMetrics();
                car.getRealMetrics(m);
                carWidth = size[0];
                carHeight = size[1];
                carDpi = m.densityDpi;
            }
            id = carDisplayId;
            CarActivity.showApps(carWidth, carHeight);
        }
        if (!CarActivity.isShowing()) {
            try {
                ActivityOptions o = ActivityOptions.makeBasic();
                o.setLaunchDisplayId(car.getDisplayId());
                context.startActivity(new Intent(context, CarActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), o.toBundle());
            } catch (RuntimeException e) {
                Log.w(TAG, "car activity to the front", e);
            }
        }
        return id == Display.INVALID_DISPLAY ? null : displays().getDisplay(id);
    }

    private DisplayManager displays() {
        return context.getSystemService(DisplayManager.class);
    }

    /** 后台线程。第一次时建显示器，有 Surface 就同时接上。 */
    private Display makeCarDisplay(IInjector i) throws RemoteException {
        int id;
        synchronized (carLock) {
            if (carDisplayId == Display.INVALID_DISPLAY) {
                carDisplayId = i.createVirtualDisplay("xdesx", carWidth, carHeight, carDpi, carSurface, CAR_REFRESH_HZ);
                Log.i(TAG, "made display=" + carDisplayId + " for apps, " + carWidth + "x" + carHeight
                    + " " + carDpi + " dpi, surface " + (carSurface != null ? "attached" : "not ready"));
            }
            id = carDisplayId;
        }
        Display d = displays().getDisplay(id);
        if (d == null) throw new IllegalStateException(text(R.string.xd_app_no_such_display, id));
        return d;
    }

    /** 主线程，CarActivity 的 Surface 来了或要走了。要走时在这里摘下，返回后它就没了。 */
    private void attachCarSurface(Surface s) {
        synchronized (carLock) {
            carSurface = s;
            IInjector i = injector;
            if (i == null || carDisplayId == Display.INVALID_DISPLAY) return;
            try {
                i.setVirtualDisplaySurface(carDisplayId, s);
                Log.i(TAG, "car surface " + (s != null ? "attached to" : "detached from") + " display=" + carDisplayId);
            } catch (RemoteException | RuntimeException e) {
                Log.w(TAG, "car surface not " + (s != null ? "attached" : "detached"), e);
            }
        }
    }

    /** Answers on connection, whichever source gives the injector. Shizuku first when it can be used. */
    private void connectInjector() {
        viaShell = shizukuState() != SHIZUKU_READY;
        // Remembered for the next process: a Shizuku user whose binder has not arrived yet is waiting, not lost
        if (!viaShell) sourcePrefs.edit().putBoolean(PREF_ON_SHIZUKU, true).apply();
        if (viaShell) shell.openSession(connection);
        else Shizuku.bindUserService(serviceArgs(), connection);
    }

    private Shizuku.UserServiceArgs serviceArgs() {
        if (args == null) {
            args = new Shizuku.UserServiceArgs(new ComponentName(context.getPackageName(), InjectorService.class.getName()))
                .daemon(false)
                .processNameSuffix("injector")
                .debuggable(false)
                .version(ShellActivation.installVersion(context));
        }
        return args;
    }

    private Shizuku.UserServiceArgs wirelessArgs;

    /**
     * A second injector for the wireless display, which has to outlive app sessions: stopping an app session shuts its
     * injector down with its displays. The built-in server first, as another session: it stays up while Shizuku is often
     * killed in the background. Through Shizuku it is another process (its own tag). Answered on c. Returns whether it
     * went through Shizuku, or null when no injector can start.
     */
    Boolean openWirelessInjector(ServiceConnection c) {
        if (shell.isRunning()) {
            shell.openWirelessSession(c);
            return false;
        }
        if (shizukuState() == SHIZUKU_READY) {
            if (wirelessArgs == null) {
                wirelessArgs = new Shizuku.UserServiceArgs(new ComponentName(context.getPackageName(), InjectorService.class.getName()))
                    .tag("wireless")
                    .daemon(false)
                    .processNameSuffix("wireless")
                    .debuggable(false)
                    .version(ShellActivation.installVersion(context));
            }
            Shizuku.bindUserService(wirelessArgs, c);
            sourcePrefs.edit().putBoolean(PREF_ON_SHIZUKU, true).apply();
            return true;
        }
        return null;
    }

    // The desktop and its encoder must never obtain the same shell or Shizuku session.
    private Shizuku.UserServiceArgs desktopControllerArgs;
    Boolean openDesktopController(ServiceConnection connection) {
        if(shell.isRunning()){
            shell.openSplitSession(connection);
            return false;
        }
        if(shizukuState()!=SHIZUKU_READY)return null;
        if(desktopControllerArgs==null)desktopControllerArgs=new Shizuku.UserServiceArgs(
                new ComponentName(context.getPackageName(),InjectorService.class.getName()))
                .tag("xdesx-controller").daemon(false).processNameSuffix("xdesx_controller")
                .debuggable(false).version(ShellActivation.installVersion(context));
        Shizuku.bindUserService(desktopControllerArgs,connection);
        return true;
    }
    void closeDesktopController(ServiceConnection connection,boolean viaShizuku){
        if(viaShizuku && desktopControllerArgs!=null && Shizuku.pingBinder())
            Shizuku.unbindUserService(desktopControllerArgs,connection,true);
    }

    /** After the injector's shutdown. A built-in session needs nothing more. */
    void closeWirelessInjector(ServiceConnection c, boolean viaShizuku) {
        if (viaShizuku && wirelessArgs != null && Shizuku.pingBinder()) Shizuku.unbindUserService(wirelessArgs, c, true);
    }

    /** This injector still belongs to the session that was started with this generation: stop() may have come since. */
    private boolean current(IInjector i, int gen) {
        return injector == i && generation == gen;
    }

    /** Background thread: the calls below can take a moment. Each step first checks that the session is still the same. */
    private void prepare(final int gen) {
        IInjector i = injector;
        Display d = display;
        // Null when the app on the display went away and the injector came back after that: there is nothing to start
        final AppCatalog.App a = app;
        if (i == null || (d == null && !onCar) || !current(i, gen)) return;
        try {
            i.attach(fromInjector, context.getPackageName());
            if (d == null) {
                final Display made;
                try {
                    made = makeCarDisplay(i);
                } catch (RuntimeException e) {
                    // The system refused the display, the reason comes from createVirtualDisplay
                    Log.w(TAG, "no display for apps on the car", e);
                    failIfCurrent(gen, text(R.string.xd_app_no_car_display, ShellText.localize(context, e.getMessage())));
                    return;
                }
                d = made;
                ui.post(() -> {
                    if (!active || display != null || generation != gen) return;
                    display = made;
                    attachOverlays(made);
                });
            }
            if (!current(i, gen)) return;
            int[] size = logicalSize(d);
            String error = i.configure(fromInjector, d.getDisplayId(), size[0], size[1], a != null ? a.packageName : null, mouseSpeed);
            if (error != null) {
                failIfCurrent(gen, text(R.string.xd_app_cannot_inject, ShellText.localize(context, error)));
                return;
            }
            if (!current(i, gen)) return;
            i.setEnabled(true);
            i.setWebKeyboard(browserLayout);
            i.setTouchMode(touchModeFor(a));
            i.setWatchSession(!alwaysShowCursor);
            ui.post(() -> {
                if (current(i, gen)) audioRoute.attachInjector(i);
            });
            loadDensity(i, d);
            clearLeftDensities(i, d.getDisplayId());
            if (!current(i, gen)) return;
            if (a != null) applyFullscreenFor(i, a);
            // 启动之前设，冷启动时应用一开始就是对的大小。桌面窗口这时还在前面，它声明了自己处理 density，不会重建
            applyDensityFor(i, d, a);
            if (a != null && current(i, gen)) launch(i, d, a, gen);
        } catch (RemoteException e) {
            failIfCurrent(gen, text(R.string.xd_app_injector_gone_detail, e.getMessage()));
        }
    }

    private void failIfCurrent(final int gen, final String message) {
        ui.post(() -> {
            if (generation == gen) fail(message);
        });
    }

    private void launch(IInjector i, Display d, final AppCatalog.App a, final int gen) throws RemoteException {
        // Another app's Presentation window would cover what we start. Say so, and leave that app alone.
        String presenting = i.findPresentation(d.getDisplayId());
        if (presenting != null) {
            Log.i(TAG, "presentation on the external display: " + presenting);
            ui.post(() -> {
                if (listener != null) listener.onAppMessage(text(R.string.xd_app_presentation, a.label));
            });
        }
        String error = i.startApp(a.component(), d.getDisplayId());
        if (error != null) {
            Log.w(TAG, "am start: " + error);
            error = launchFromApp(a, d);
        }
        final String result = error;
        ui.post(() -> {
            if (!active || generation != gen) return;
            if (result != null) {
                fail(text(R.string.xd_app_cannot_launch, a.label, ShellText.localize(context, result)));
                return;
            }
            started = true;
            if (forwardOnReturn || browserLayout != null) setForwarding(true);
            forwardOnReturn = false;
            if (listener != null) listener.onAppStarted();
        });
    }

    /**
     * Fallback when the injector cannot start it. setLaunchWindowingMode is hidden and may be refused for a normal
     * app. Without it the system picks the mode, which on a display in desktop mode can be a window.
     */
    private String launchFromApp(AppCatalog.App target, Display d) {
        try {
            Intent i = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
                .setComponent(ComponentName.unflattenFromString(target.flat()))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
            ActivityOptions o = ActivityOptions.makeBasic();
            o.setLaunchDisplayId(d.getDisplayId());
            try {
                Method m = ActivityOptions.class.getMethod("setLaunchWindowingMode", int.class);
                m.invoke(o, WINDOWING_MODE_FULLSCREEN);
            } catch (ReflectiveOperationException | RuntimeException e) {
                Log.i(TAG, "windowing mode not settable from the app: " + e);
            }
            if (target.inOtherProfile()) {
                context.getSystemService(LauncherApps.class).startMainActivity(i.getComponent(), target.userHandle(), null, o.toBundle());
                return null;
            }
            context.startActivity(i, o.toBundle());
            return null;
        } catch (RuntimeException e) {
            return String.valueOf(e.getMessage());
        }
    }

    private void fail(String message) {
        if (!active) return;
        stop();
        if (listener != null) listener.onAppFailed(message);
    }

    /** The service died: Shizuku or the built-in server was stopped or the process was killed. Grabs ended with it. */
    private void lostInjector() {
        injector = null;
        cursor.setRemote(null);
        gameMode = false;  // a new injector starts without it and would never report the end
        audioRoute.detachInjector();
        forgetDensity(-1);
        forwarding = false;
        cursor.hide();
        // The car's display went with the process and its apps to the phone. A new injector makes a new one, see prepare
        synchronized (carLock) {
            carDisplayId = Display.INVALID_DISPLAY;
        }
        if (onCar && display != null) {
            display = null;
            cursor.remove();
            touchDots.remove();
        }
        // The sound route outlives the process, and only a new injector can set it right and later clear it
        ui.postDelayed(rebind, REBIND_DELAY_MS);
        if (!active) return;
        if (!started) {
            fail(text(R.string.xd_injector_gone));
            return;
        }
        if (listener != null) listener.onAppStateChanged();
    }

    /** Shizuku 或内置服务就绪就连上，声音输出才选得准。没有就算了：Termux 桌面不需要它们，也不弹授权。 */
    private IMacKeyboard macKeyboard;
    void macKeyboard(IMacKeyboard target) {
        macKeyboard = target;
        IInjector i = injector;
        if (i != null) {
            try { i.macKeyboard(target); }
            catch (RemoteException e) { Log.w(TAG, "Mac keyboard capture", e); }
        } else if (target != null) connectForAudio();
    }

    void connectForAudio() {
        if (injector != null || audioBinding || active || stopping || !injectorReady()) return;
        audioBinding = true;
        audioRoute.setPending(true);
        try {
            connectInjector();
        } catch (RuntimeException e) {
            audioBinding = false;
            audioRoute.setPending(false);
            Log.w(TAG, "audio only bind", e);
        }
    }

    private void rebindInjector() {
        if (active) {
            // The built-in server died. Comes back through onInjectorSourceChanged if it can start again
            if (!injectorReady()) shell.retry();
            reconnect();
        } else if (DesktopSession.get(context).isActive()) connectForAudio();
    }

    /** After Shizuku or the built-in server came back. */
    void reconnect() {
        if (!active || injector != null || !injectorReady()) return;
        try {
            connectInjector();
        } catch (RuntimeException e) {
            Log.w(TAG, "rebind", e);
        }
    }

    void setForwarding(boolean on) {
        IInjector i = injector;
        try {
            if (i != null) i.setForwarding(on);
        } catch (RemoteException ignored) { }
    }

    /** The layout of the browser's keyboard, null without a browser. */
    private String browserLayout;
    private boolean forwardingBeforeBrowser;

    /** A browser means someone at a computer with a keyboard and mouse: it takes over when it comes. */
    void setBrowserLayout(String layout) {
        boolean first = browserLayout == null;
        if (first) forwardingBeforeBrowser = forwarding;
        browserLayout = layout;
        sendWebKeyboard();
        if (first && !forwarding) setForwarding(true);
    }

    void browserGone() {
        if (browserLayout == null) return;
        browserLayout = null;
        sendWebKeyboard();
        if (!forwardingBeforeBrowser) setForwarding(false);
    }

    private void sendWebKeyboard() {
        IInjector i = injector;
        try {
            if (i != null) i.setWebKeyboard(browserLayout);
        } catch (RemoteException ignored) { }
    }

    /**
     * 切换外接屏上的应用，不回选择界面。已经在运行的应用只是回到前台：am start 用的是桌面点图标同样的 Intent 和标志，
     * 系统把现有任务拿到前面，不重启。成功后才换输入方式；失败就留在原来的应用上。
     */
    void switchTo(final AppCatalog.App a) {
        final IInjector i = injector;
        final Display d = display;
        if (i == null || d == null) return;
        new Thread(() -> {
            String error;
            try {
                applyFullscreenFor(i, a);
                // 启动之前设，这样冷启动的应用一开始就是对的大小。已经在运行的应用切回来也一样
                applyDensityFor(i, d, a);
                error = i.startApp(a.component(), d.getDisplayId());
                if (error != null) {
                    Log.w(TAG, "am start: " + error);
                    error = launchFromApp(a, d);
                }
                if (error == null) {
                    // The profile first, on the main thread: the injector may report the new app in session at once after
                    // setApp, and a profile set after that report would clear it for good
                    ui.post(() -> cursorPolicy.setProfile(AppInputProfile.forPackage(a.packageName)));
                    i.setApp(a.packageName);
                    i.setTouchMode(touchModeFor(a));
                } else {
                    applyDensityFor(i, d, app);  // 还留在原来的应用上
                }
            } catch (RemoteException e) {
                error = text(R.string.xd_injector_gone);
            }
            final String result = error;
            ui.post(() -> {
                if (result != null) {
                    if (listener != null) listener.onAppMessage(text(R.string.xd_app_cannot_switch, a.label, ShellText.localize(context, result)));
                    return;
                }
                if (!active) return;
                app = a;
                updateCursor();
                context.startForegroundService(new Intent(context, DesktopService.class)
                    .putExtra(DesktopService.EXTRA_TITLE, text(R.string.xd_app_running_title, a.label)));
                if (listener != null) listener.onAppStateChanged();
            });
        }, "xdesk-app-switch").start();
    }

    /**
     * 外接屏要换成 Termux 桌面。应用的任务留在后面，注入服务也留着（切回来快）。键鼠交还，热键关掉，光标去掉：
     * 桌面有自己的光标，也通过安卓读同一套键鼠。
     */
    void suspend() {
        if (!active) return;
        // An app still being started must not come up over what takes the display now (prepare and launch check this)
        generation++;
        forwardOnReturn = forwarding;
        appBehindDesktop = started;
        ui.removeCallbacks(bindTimeout);
        ui.removeCallbacks(cursorTimer);
        setForwarding(false);
        IInjector i = injector;
        try {
            if (i != null) i.setEnabled(false);
            // 桌面有自己的 DPI 设置，外接屏回到默认再放桌面窗口。切回应用时再设
            if (i != null && display != null) {
                clearDensity(i, display, densityKey);
                forgetDensity(0);
            }
        } catch (RemoteException ignored) { }
        active = false;
        started = false;
        forwarding = false;
        display = null;
        cursor.remove();
        touchDots.remove();
        // 车机上换成桌面窗口：应用留在自己的显示器上，CarActivity 回到仪表盘
        CarActivity.showApps(0, 0);
    }

    private void loadDensity(IInjector i, Display d) throws RemoteException {
        densityKey = densityKey(i, d);
        defaultDensity = i.displayDefaultDensity(d.getDisplayId());
        // Set by a session that could not clear it: this time clear it whatever this process knows, see applyDensityFor
        if (!onCar && forcedDensities.contains(densityKey)) forgetDensity(-1);
    }

    private static String densityKey(IInjector i, Display d) throws RemoteException {
        String unique = i.displayUniqueId(d.getDisplayId());
        // The name is less exact, but better than not remembering
        return unique != null ? unique : "name:" + d.getName();
    }

    /**
     * Every wired external display that Android would squeeze (its size has another shape than its panel: the
     * anisotropy correction of a wrong EDID size) is shown on its whole panel instead (PanelFit), and given back
     * when its own shape comes right. Done wherever leftover densities are cleared, so whenever the injector is
     * there for a display. Background thread.
     */
    private void fitPanels(IInjector i) throws RemoteException {
        for (Display d : displays().getDisplays()) {
            int id = d.getDisplayId();
            if (id == Display.DEFAULT_DISPLAY || !TargetDisplay.isReal(d)) continue;
            Display.Mode m = d.getMode();
            int w = Math.max(m.getPhysicalWidth(), m.getPhysicalHeight()), h = Math.min(m.getPhysicalWidth(), m.getPhysicalHeight());
            String key = densityKey(i, d);
            String r = i.fitPanel(id, w, h, fittedPanels.contains(key));
            if ("set".equals(r)) fittedPanels.edit().putBoolean(key, true).apply();
            else if ("cleared".equals(r)) fittedPanels.edit().remove(key).apply();
            if (r != null) Log.i(TAG, "display " + id + " panel " + w + "x" + h + ": " + r);
        }
    }

    /** A display came: it is fitted to its panel when the injector is there (fitPanels). */
    void checkPanels() {
        final IInjector i = injector;
        if (i == null) return;
        new Thread(() -> {
            try {
                fitPanels(i);
            } catch (RemoteException e) {
                Log.w(TAG, "panels", e);
            }
        }, "xdesk-panel-fit").start();
    }

    /**
     * The system keeps a forced density across replugging and reboots, keyed by the display. A session that ended with
     * its display unplugged, or with its injector dead, could not clear it, so the display keeps it until xdesx sees it
     * again. Background thread.
     *
     * @param skip the display the caller sets itself, or INVALID_DISPLAY
     */
    private void clearLeftDensities(IInjector i, int skip) throws RemoteException {
        fitPanels(i);
        if (forcedDensities.getAll().isEmpty()) return;
        for (Display d : displays().getDisplays()) {
            int id = d.getDisplayId();
            if (id == Display.DEFAULT_DISPLAY || id == skip) continue;
            String key = densityKey(i, d);
            if (!forcedDensities.contains(key)) continue;
            String error = i.setDisplayDensity(id, 0);
            if (error == null) forcedDensities.edit().remove(key).apply();
            else Log.w(TAG, "density left on display " + id + ": " + error);
        }
    }

    /** The Termux desktop's display and the density it wants there, see setDesktopDensity. */
    private Display desktopDisplay;
    private int desktopDpi;

    /**
     * Interface size of the display while a Termux desktop is on it, 0 for its own. Only Android's windows there use
     * it, the input method's candidates above all; X has its own DPI. Applied when the injector is there, which for a
     * desktop may be a little later.
     */
    void setDesktopDensity(Display d, int dpi) {
        desktopDisplay = d;
        desktopDpi = dpi;
        final IInjector i = injector;
        if (i == null || active) return;
        new Thread(() -> {
            try {
                applyDesktopDensity(i);
            } catch (RemoteException e) {
                Log.w(TAG, "desktop density", e);
            }
        }, "xdesk-density").start();
    }

    /** The desktop is gone: nothing to apply later. What was set goes with the injector or the next app. */
    void desktopEnded() {
        desktopDisplay = null;
    }

    /** Background thread. */
    private void applyDesktopDensity(IInjector i) throws RemoteException {
        Display d = desktopDisplay;
        int dpi = desktopDpi;
        if (d == null || active) return;
        synchronized (densityLock) {
            String key = densityKey(i, d);
            String error = i.setDisplayDensity(d.getDisplayId(), dpi > 0 ? dpi : forcedDensities.contains(key) ? 0 : -1);
            if (error != null) {
                Log.w(TAG, "desktop density: " + error);
                return;
            }
            if (dpi > 0) forcedDensities.edit().putBoolean(key, true).apply();
            else forcedDensities.edit().remove(key).apply();
            // Not known to the apps: the next one sets its own again
            appliedDensity = -1;
        }
    }

    /** 这个应用该用的值：它自己的，否则这台显示器的默认值，都没有是 0。 */
    private int wantedDensity(AppCatalog.App a) {
        int own = appDensity(a);
        return own > 0 ? own : savedDensity();
    }

    /** 值没变就什么都不做：每次改动应用都要重新布局。 */
    private void applyDensityFor(IInjector i, Display d, AppCatalog.App a) throws RemoteException {
        synchronized (densityLock) {
            int want = wantedDensity(a);
            if (want == appliedDensity) return;
            // 不知道留着什么时，清除要不看是谁设的
            String error = i.setDisplayDensity(d.getDisplayId(), want > 0 ? want : appliedDensity < 0 ? 0 : -1);
            if (error != null) {
                densityFailed(error);
                return;
            }
            appliedDensity = want;
            String key = densityKey;
            // The car's display is new each time and ends with the session
            if (key != null && !onCar) {
                if (want > 0) forcedDensities.edit().putBoolean(key, true).apply();
                else forcedDensities.edit().remove(key).apply();
            }
        }
    }

    /** Back to the display's own density, also when an earlier session left one. */
    private void clearDensity(IInjector i, Display d, String key) throws RemoteException {
        boolean left = key != null && forcedDensities.contains(key);
        String error = i.setDisplayDensity(d.getDisplayId(), left ? 0 : -1);
        if (error != null) Log.w(TAG, "density not cleared: " + error);
        else if (left) forcedDensities.edit().remove(key).apply();
    }

    private void forgetDensity(int value) {
        synchronized (densityLock) {
            appliedDensity = value;
        }
    }

    /** 这个应用自己的值，跟随默认时是 0。 */
    boolean isFullscreenDefault() {
        return fullscreenPrefs.getBoolean("default", false);
    }

    /** 下次启动应用时生效：改动会让系统结束应用，不在这里动正在用的那些。 */
    void setFullscreenDefault(boolean on) {
        fullscreenPrefs.edit().putBoolean("default", on).apply();
    }

    int appFullscreen(AppCatalog.App a) {
        return fullscreenPrefs.getInt("mode_" + a.packageName, FULLSCREEN_FOLLOW);
    }

    /** 正在外接屏上的应用立刻生效：系统结束它，再打开。 */
    void setAppFullscreen(final AppCatalog.App a, int mode) {
        fullscreenPrefs.edit().putInt("mode_" + a.packageName, mode).apply();
        final IInjector i = injector;
        final Display d = display;
        if (i == null || d == null || !active || !started || app == null || !app.packageName.equals(a.packageName)) return;
        new Thread(() -> {
            try {
                if (applyFullscreenFor(i, a)) i.startApp(a.component(), d.getDisplayId());
            } catch (RemoteException e) {
                Log.w(TAG, "fullscreen", e);
            }
        }, "xdesk-fullscreen").start();
    }

    /** 启动之前调用。值没变就什么都不做。背景线程。@return 改了，应用已被结束 */
    private boolean applyFullscreenFor(IInjector i, AppCatalog.App a) throws RemoteException {
        if (!fullscreenSupported()) return false;
        int mode = appFullscreen(a);
        boolean want = mode == FULLSCREEN_FOLLOW ? isFullscreenDefault() : mode == FULLSCREEN_ON;
        String key = APPLIED + a.packageName;
        if (want == fullscreenPrefs.getBoolean(key, false)) return false;
        String error = i.setAppFullscreen(a.packageName, want);
        if (error != null) {
            Log.w(TAG, "fullscreen " + a.packageName + ": " + error);
            ui.post(() -> {
                if (listener != null) listener.onAppMessage(text(R.string.xd_app_cannot_fullscreen, a.label, ShellText.localize(context, error)));
            });
            return false;
        }
        fullscreenPrefs.edit().putBoolean(key, want).apply();
        return true;
    }

    /** UNIVERSAL_RESIZABLE_BY_DEFAULT 是 Android 16 的大屏规则，之前的系统没有。 */
    static boolean fullscreenSupported() {
        return Build.VERSION.SDK_INT >= 36;
    }

    /**
     * 恢复所有应用：去掉 xdesx 设过的横屏全屏，默认和每个应用的选择都回到关。系统会结束改动的应用，外接屏上的那个再打开。
     * 结果从 listener 说。
     *
     * @return false 没有注入服务，什么都没改
     */
    boolean resetFullscreen() {
        final IInjector i = injector;
        if (i == null) return false;
        final List<String> changed = new ArrayList<>();
        SharedPreferences.Editor edit = fullscreenPrefs.edit();
        for (Map.Entry<String, ?> e : fullscreenPrefs.getAll().entrySet()) {
            String key = e.getKey();
            if (key.startsWith(APPLIED) && Boolean.TRUE.equals(e.getValue())) changed.add(key.substring(APPLIED.length()));
            else if (!key.startsWith(APPLIED)) edit.remove(key);
        }
        edit.apply();
        final AppCatalog.App shown = active && started ? app : null;
        final Display d = display;
        new Thread(() -> {
            int failed = 0;
            boolean restart = false;
            for (String pkg : changed) {
                try {
                    String error = i.setAppFullscreen(pkg, false);
                    if (error != null) {
                        Log.w(TAG, "fullscreen reset " + pkg + ": " + error);
                        failed++;
                        continue;
                    }
                } catch (RemoteException e) {
                    failed++;
                    continue;
                }
                fullscreenPrefs.edit().remove(APPLIED + pkg).apply();
                restart |= shown != null && shown.packageName.equals(pkg);
            }
            try {
                if (restart && d != null) i.startApp(shown.component(), d.getDisplayId());
            } catch (RemoteException e) {
                Log.w(TAG, "fullscreen reset restart", e);
            }
            final String result = failed > 0 ? context.getResources().getQuantityString(R.plurals.xd_app_restore_failed, failed, failed)
                : context.getResources().getQuantityString(R.plurals.xd_app_restored, changed.size(), changed.size());
            ui.post(() -> {
                if (listener != null) listener.onAppMessage(result);
            });
        }, "xdesk-fullscreen-reset").start();
        return true;
    }

    int appDensity(AppCatalog.App a) {
        return a != null ? appDensities.getInt(a.packageName, 0) : 0;
    }

    /** @param dpi 0 跟随默认 */
    void setAppDensity(AppCatalog.App a, int dpi) {
        if (dpi > 0) appDensities.edit().putInt(a.packageName, dpi).apply();
        else appDensities.edit().remove(a.packageName).apply();
        if (active && started && app != null && app.packageName.equals(a.packageName)) applyCurrentDensity(false);
    }

    private void applyCurrentDensity(final boolean forceClear) {
        final IInjector i = injector;
        final Display d = display;
        final AppCatalog.App current = app;
        if (i == null || d == null) return;
        new Thread(() -> {
            try {
                synchronized (densityLock) {
                    if (forceClear && wantedDensity(current) == 0) appliedDensity = -1;
                    applyDensityFor(i, d, current);
                }
            } catch (RemoteException e) {
                densityFailed(text(R.string.xd_injector_gone));
            }
        }, "xdesk-density").start();
    }

    private void densityFailed(String error) {
        Log.w(TAG, "density: " + error);
        ui.post(() -> {
            if (listener != null) listener.onAppMessage(text(R.string.xd_app_cannot_density, ShellText.localize(context, error)));
        });
    }

    /** 滑块能不能用：外接屏上是安卓应用，注入服务在。 */
    boolean canSetDensity() {
        return active && started && injector != null && display != null && densityKey != null;
    }

    /** 显示器自己的 dpi，不知道时是 0。 */
    int defaultDensity() {
        return defaultDensity;
    }

    /** 用户设的值，没设过是 0。 */
    int savedDensity() {
        String key = densityKey;
        return key != null ? densities.getInt(key, 0) : 0;
    }

    /**
     * 这台显示器的默认值。外接屏上的应用有自己的值时，它不跟着变。
     *
     * @param dpi 0 回到显示器自己的，这时也清掉不是我们设的（比如手动 wm density）
     */
    void setDensity(int dpi) {
        String key = densityKey;
        if (key == null) return;
        if (dpi > 0) densities.edit().putInt(key, dpi).apply();
        else densities.edit().remove(key).apply();
        applyCurrentDensity(dpi == 0);
    }

    /** 触控模式还是键鼠模式，记在每个包上（键名沿用以前的手指设置，存过的自动算触控），默认键鼠。有自己鼠标方式的应用（RustDesk）不用触摸模式。 */
    private boolean touchModeFor(AppCatalog.App a) {
        return canUseTouchMode(a) && touchModes.tabletPackage(a.packageName);
    }

    private static boolean canUseTouchMode(AppCatalog.App a) {
        return a != null && !AppInputProfile.forPackage(a.packageName).hoverButtons;
    }

    /** 外接屏上的应用能不能切换。 */
    boolean canUseTouchMode() {
        return active && canUseTouchMode(app);
    }

    boolean isTouchMode() {
        return active && touchModeFor(app);
    }

    void toggleTouchMode() {
        if (canUseTouchMode()) setTouchMode(app, !touchModeFor(app));
    }

    /** 顶部按钮和设置卡片改的是同一个值。 */
    void setTouchMode(AppCatalog.App a, boolean on) {
        touchModes.setPackage(a.packageName, on);
        updateCursor();
        IInjector i = injector;
        if (i == null || !active || app == null || !app.packageName.equals(a.packageName)) return;
        try {
            i.setTouchMode(on);
        } catch (RemoteException ignored) { }
    }

    boolean isTouchMode(AppCatalog.App a) {
        return touchModeFor(a);
    }

    static boolean touchModeAllowed(AppCatalog.App a) {
        return canUseTouchMode(a);
    }

    /** 触控模式：多指的一帧。外接屏上的点由注入那边告诉我们，它才知道手指实际在哪。 */
    void touchFrame(int action, int[] ids, float[] x, float[] y) {
        IInjector i = injector;
        try {
            if (i != null) i.touchFrame(action, ids, x, y);
        } catch (RemoteException ignored) { }
    }

    /** 外接屏的逻辑尺寸，不知道时是 null。 */
    int[] displaySize() {
        Display d = display;
        return d != null ? logicalSize(d) : null;
    }

    /** 关闭应用要靠注入服务。 */
    boolean canCloseApps() {
        return injector != null;
    }

    /** Back 之后外接屏前面是什么。还是原来的应用就什么都不做。 */
    private void topAppChanged(String pkg) {
        if (!active || !started) return;
        if (app != null && app.packageName.equals(pkg)) return;
        AppCatalog.App now = pkg.isEmpty() ? null : AppCatalog.get(context).findPackage(pkg);
        if (now == null) {
            currentAppGone();
            return;
        }
        // 露出了后面的另一个应用：输入方式和界面大小跟着它
        app = now;
        IInjector i = injector;
        try {
            if (i != null) {
                i.setApp(now.packageName);
                i.setTouchMode(touchModeFor(now));
            }
        } catch (RemoteException ignored) { }
        cursorPolicy.setProfile(AppInputProfile.forPackage(now.packageName));
        updateCursor();
        applyCurrentDensity(false);
        if (listener != null) listener.onAppStateChanged();
    }

    /** 输入方式回到普通，界面值回到默认，让用户选下一个。 */
    private void currentAppGone() {
        if (app == null) return;
        app = null;
        IInjector i = injector;
        try {
            if (i != null) i.setApp("");
        } catch (RemoteException ignored) { }
        cursorPolicy.setProfile(AppInputProfile.forPackage(null));
        updateCursor();
        applyCurrentDensity(false);
        if (listener != null) {
            listener.onAppStateChanged();
            listener.onAppGone();
        }
    }

    void sendBack() {
        IInjector i = injector;
        try {
            if (i != null) i.sendBack();
        } catch (RemoteException ignored) { }
    }

    /**
     * 关闭一个应用（移除它的任务，和从最近任务划掉一样）。如果它正在外接屏上，外接屏上就没有我们放的应用了，
     * 见 currentAppGone。
     */
    void closeApp(final AppCatalog.App a) {
        final IInjector i = injector;
        if (i == null) return;
        new Thread(() -> {
            String error;
            try {
                error = i.closeApp(a.packageInUser());
            } catch (RemoteException e) {
                error = text(R.string.xd_injector_gone);
            }
            final String result = error;
            ui.post(() -> {
                if (result != null) {
                    if (listener != null) listener.onAppMessage(text(R.string.xd_app_cannot_close, a.label, ShellText.localize(context, result)));
                    return;
                }
                if (!active || app == null || !app.packageName.equals(a.packageName)) return;
                currentAppGone();
            });
        }, "xdesk-app-close").start();
    }

    void setAlwaysShowCursor(boolean always) {
        alwaysShowCursor = always;
        cursorPolicy.setAlwaysShow(always);
        updateCursor();
        IInjector i = injector;
        try {
            if (i != null) i.setWatchSession(!always);
        } catch (RemoteException ignored) { }
    }

    void setMouseSpeed(float speed) {
        mouseSpeed = speed;
        IInjector i = injector;
        try {
            if (i != null) i.setMouseSpeed(speed);
        } catch (RemoteException ignored) { }
    }


    /** The privacy cover: the external screen's apps silent while it is up (InjectorService.muteApps). */
    void muteApps(boolean on) {
        IInjector i = injector;
        try {
            if (i != null) i.muteApps(on);
        } catch (RemoteException ignored) { }
    }

    void setHotkeyAllowed(boolean allowed) {
        IInjector i = injector;
        try {
            if (i != null) i.setHotkeyAllowed(allowed);
        } catch (RemoteException ignored) { }
    }

    void focusExternal() {
        IInjector i = injector;
        try {
            if (i != null) i.focusExternal();
        } catch (RemoteException ignored) { }
    }

    /** Keyboard focus to the top task of this display, the phone is 0. */
    void focusDisplay(int id) {
        IInjector i = injector;
        try {
            if (i != null) i.focusDisplay(id);
        } catch (RemoteException ignored) { }
    }

    /** Candidates and the soft keyboard on this display, or back where they were. */
    void setImeOnDisplay(int id, boolean on) {
        IInjector i = injector;
        try {
            if (i != null) i.setImeOnDisplay(id, on);
        } catch (RemoteException ignored) { }
    }

    void phoneTouched() {
        IInjector i = injector;
        try {
            if (i != null) i.phoneTouched();
        } catch (RemoteException ignored) { }
    }

    /** The on-screen gamepad (GAMEPAD.md): the device made, nothing pressed. A state also makes it, after a reconnect. */
    void gamepadOpen() {
        IInjector i = injector;
        try {
            if (i != null) i.gamepadOpen();
        } catch (RemoteException ignored) { }
    }

    void gamepad(int buttons, int hat, int lx, int ly, int rx, int ry, int lt, int rt) {
        IInjector i = injector;
        try {
            if (i != null) i.gamepad(buttons, hat, lx, ly, rx, ry, lt, rt);
        } catch (RemoteException ignored) { }
    }

    /** Nothing pressed; the device stays for the session. */
    void gamepadEnd() {
        IInjector i = injector;
        try {
            if (i != null) i.gamepadEnd();
        } catch (RemoteException ignored) { }
    }

    /** The display id is not stable across replugging, so follow the events and never remember one for longer. */
    void displayRemoved(int id) {
        if (display == null || display.getDisplayId() != id) return;
        display = null;
        forgetDensity(0);
        setForwarding(false);
        cursor.remove();
        touchDots.remove();
        if (listener != null) listener.onAppStateChanged();
    }

    void displayAdded(Display d) {
        if (!active || !started || display != null) return;
        display = d;
        forgetDensity(0);
        attachOverlays(d);
        final IInjector i = injector;
        if (i != null) {
            final AppCatalog.App a = app;
            final int gen = generation;
            new Thread(() -> {
                try {
                    int[] size = logicalSize(d);
                    i.setDisplay(d.getDisplayId(), size[0], size[1]);
                    loadDensity(i, d);
                    clearLeftDensities(i, d.getDisplayId());
                    applyDensityFor(i, d, a);
                    if (a != null) launch(i, d, a, gen);
                } catch (RemoteException e) {
                    Log.w(TAG, "move to new display", e);
                }
            }, "xdesk-app-move").start();
        }
        if (listener != null) listener.onAppStateChanged();
    }

    void displayChanged(int id) {
        Display d = display;
        IInjector i = injector;
        if (d == null || d.getDisplayId() != id) return;
        // The edges and the cursor follow the size even while the injector is away: nothing would set them later
        int[] size = logicalSize(d);
        cursorPolicy.setHeight(size[1]);
        pointerWidth = size[0];
        cursor.displayChanged(d);
        touchDots.displayChanged(d);
        if (i == null) return;
        try {
            i.setDisplay(id, size[0], size[1]);
        } catch (RemoteException ignored) { }
    }

    /** Stop forwarding, remove the cursor and clear the sound route. The app itself keeps running, and so does any Termux desktop. Apps on the car go to the phone, because their display ends. */
    void stop() {
        stop(-1, null);
    }

    /**
     * The whole session ends (xdesx was swiped away, or 结束 xdesx): the same as stop, but apps on the external display first go back to
     * the phone, not closed. Without an injector that cannot happen and they stay where they are.
     *
     * @param externalDisplay the display to empty, or -1
     * @param done runs on the main thread when it is over
     */
    void endSession(int externalDisplay, Runnable done) {
        stop(externalDisplay, done);
    }

    private void stop(final int moveFrom, final Runnable done) {
        ui.removeCallbacks(bindTimeout);
        gameMode = false;
        ui.removeCallbacks(cursorTimer);
        ui.removeCallbacks(rebind);
        forwardOnReturn = false;
        audioBinding = false;
        appBehindDesktop = false;
        stopping = true;
        generation++;
        // Cleared below. Unknown stays unknown: a dead injector may have left a value, which only a forced clear removes
        synchronized (densityLock) {
            if (appliedDensity > 0) appliedDensity = 0;
        }
        final Display shown = onCar ? null : display;
        final String shownKey = densityKey;
        audioRoute.detachInjector();
        boolean desktopActive = DesktopSession.get(context).isActive();
        active = false;
        started = false;
        forwarding = false;
        display = null;
        cursor.remove();
        touchDots.remove();
        // The car's display ends with the injector below, so its apps always go back to the phone
        final int carId;
        synchronized (carLock) {
            carId = carDisplayId;
            carDisplayId = Display.INVALID_DISPLAY;
        }
        onCar = false;
        CarActivity.showApps(0, 0);
        final IInjector i = injector;
        injector = null;
        cursor.setRemote(null);
        final Shizuku.UserServiceArgs a = args;
        final boolean shellSession = viaShell;
        // The built-in server stays for the next session, so its death is no longer about this one
        if (shellSession) shell.closeSession();
        new Thread(() -> {
            try {
                for (int from : new int[]{carId, moveFrom}) {
                    if (i == null || from < 0) continue;
                    String error = i.returnToPhone(from);
                    if (error != null) {
                        Log.w(TAG, "tasks not moved back: " + error);
                        ui.post(() -> android.widget.Toast.makeText(context, text(R.string.xd_app_not_moved_back, ShellText.localize(context, error)), android.widget.Toast.LENGTH_LONG).show());
                    }
                }
                if (carId >= 0) Log.i(TAG, "display=" + carId + " for apps ends with the session");
                // The injector would clear what it set too, but only here does xdesx learn that it worked
                if (i != null && shown != null) clearDensity(i, shown, shownKey);
                // Lifts everything held before the process goes away
                if (i != null) i.shutdown();
            } catch (RemoteException ignored) { }
            try {
                if (!shellSession && a != null && Shizuku.pingBinder()) Shizuku.unbindUserService(a, connection, true);
            } catch (RuntimeException e) {
                Log.w(TAG, "unbind", e);
            }
            ui.post(() -> {
                stopping = false;
                if (done != null) done.run();
                rebindInjector();
            });
        }, "xdesk-app-stop").start();
        // endSession keeps the foreground service until the moves are done, or the process could be killed before that
        if (done == null && !desktopActive) DesktopService.stopIfIdle(context);
    }
}
