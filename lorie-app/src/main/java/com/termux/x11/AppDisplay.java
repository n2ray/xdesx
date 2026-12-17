package com.termux.x11;

import android.annotation.TargetApi;
import android.content.AttributionSource;
import android.content.Context;
import android.content.ContextWrapper;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.os.Build;
import android.os.Process;
import android.view.Surface;
import java.lang.reflect.Constructor;
import java.lang.reflect.InvocationTargetException;

/**
 * A display for Android apps on the car, made by the shell user and drawn into CarActivity's SurfaceView. Android Auto's
 * own display for CarActivity only takes Android Auto's and xdesx's activities, this one takes any app.
 *
 * Made the way scrcpy makes its "new display" as shell (Genymobile/scrcpy, Apache License 2.0: NewDisplayCapture and
 * wrappers/DisplayManager): a DisplayManager on a context that says it is the shell package, because the system checks
 * the package name against the calling uid. The flags are chosen from scrcpy's, see flags().
 */
final class AppDisplay {
    private static final String SHELL_PACKAGE = "com.android.shell";

    /** Hidden in DisplayManager, values as in Android 13 to 16. */
    private static final int FLAG_DESTROY_CONTENT_ON_REMOVAL = 1 << 8, FLAG_SUPPORTS_TOUCH = 1 << 6, FLAG_TRUSTED = 1 << 10, FLAG_OWN_DISPLAY_GROUP = 1 << 11,
        FLAG_ALWAYS_UNLOCKED = 1 << 12, FLAG_TOUCH_FEEDBACK_DISABLED = 1 << 13;

    // A new name prevents HyperOS from restoring legacy forced window dimensions.
    static final String WINDOW_PREFIX = "Xdesx Window ";
    static final String PHONE_DESKTOP = "xdesx phone desktop";

    private AppDisplay() { }

    /**
     * - PUBLIC: other apps may be started on it and xdesx may put its cursor window on it.
     * - OWN_CONTENT_ONLY: shows only what is on it. Without it a public display mirrors the phone.
     * - SUPPORTS_TOUCH: apps see a touch screen, which is what the car gives.
     * - TRUSTED: activities of any app may go there without allowEmbedded, and system windows such as xdesx's
     *   TYPE_APPLICATION_OVERLAY cursor are allowed.
     * - ALWAYS_UNLOCKED: the phone's lock screen does not cover it. The phone is usually locked in the car.
     * - OWN_DISPLAY_GROUP: its power state is not the phone's, so it is not put to sleep with the phone's screen.
     * - TOUCH_FEEDBACK_DISABLED: taps on the car do not make the phone vibrate.
     * Not set: DESTROY_CONTENT_ON_REMOVAL, so apps go to the phone when it ends, as from an unplugged display. SECURE,
     * which the shell may not ask for, so DRM video may be black. ROTATES_WITH_CONTENT, because the car's screen does not
     * turn: a portrait app gets bars instead of a sideways picture. PRESENTATION, so apps do not put their own
     * presentations there. OWN_FOCUS, so focus moves between displays as it does for an external display.
     */
    private static int flags(String name) {
        int f = DisplayManager.VIRTUAL_DISPLAY_FLAG_PUBLIC | DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY | FLAG_SUPPORTS_TOUCH;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            f |= FLAG_TRUSTED | FLAG_OWN_DISPLAY_GROUP | FLAG_ALWAYS_UNLOCKED | FLAG_TOUCH_FEEDBACK_DISABLED;
        }
        if (name.startsWith(AppDisplay.WINDOW_PREFIX) || PHONE_DESKTOP.equals(name)) f |= FLAG_DESTROY_CONTENT_ON_REMOVAL;
        if (name.startsWith(AppDisplay.WINDOW_PREFIX) && Build.VERSION.SDK_INT >= 34) {
            f |= 1 << 14; // OWN_FOCUS
            // A click in an Android editor must be able to make this display the IME target.
            // The Mac viewer forwards raw input; keep its display from taking top focus.
            if (name.endsWith("/" + XdesxMacActivity.class.getName())) f |= 1 << 16;
        }
        return f;
    }

    // Only the app's private display is configured. A fixed-orientation activity may still
    // letterbox itself. Leave its normal fullscreen task and input coordinates intact.
    static void followWindowOrientation(int display) {
        if (display <= android.view.Display.DEFAULT_DISPLAY) return;
        try {
            Object wm = DensityOverride.windowManager();
            wm.getClass().getMethod("setFixedToUserRotation", int.class, int.class)
                    .invoke(wm, display, 2); // IWindowManager.FIXED_TO_USER_ROTATION_ENABLED
            wm.getClass().getMethod("setIgnoreOrientationRequest", int.class, boolean.class)
                    .invoke(wm, display, true);
        } catch (ReflectiveOperationException | RuntimeException e) {
            android.util.Log.i("Xdesx", "Using default display orientation for " + display, e);
        }
    }

    /** Throws IllegalStateException with the reason, which Binder carries back to xdesx. */
    static VirtualDisplay create(String name, int width, int height, int dpi, Surface surface, float refreshRate) {
        try {
            Constructor<DisplayManager> c = DisplayManager.class.getDeclaredConstructor(Context.class);
            c.setAccessible(true);
            DisplayManager dm = c.newInstance(shellContext());
            VirtualDisplay d = refreshRate > 0 ? createAtRate(dm, name, width, height, dpi, surface, refreshRate) : null;
            if (d == null) d = dm.createVirtualDisplay(name, width, height, dpi, surface, flags(name));
            if (d == null) throw new IllegalStateException(ShellText.code(ShellText.NO_DISPLAY_MADE));
            return d;
        } catch (InvocationTargetException e) {
            throw new IllegalStateException(String.valueOf(e.getCause()));
        } catch (ReflectiveOperationException | LinkageError e) {
            throw new IllegalStateException(e.toString());
        } catch (IllegalStateException e) {
            throw e;
        } catch (RuntimeException e) {
            // SecurityException and others, as text: Binder only carries some exception types
            throw new IllegalStateException(e.toString());
        }
    }

    /** A display composited at most this often. Null if this system cannot, and it is made the plain way. */
    private static VirtualDisplay createAtRate(DisplayManager dm, String name, int width, int height, int dpi, Surface surface, float rate) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.UPSIDE_DOWN_CAKE) return null;
        try {
            android.hardware.display.VirtualDisplayConfig config = new android.hardware.display.VirtualDisplayConfig.Builder(name, width, height, dpi)
                .setSurface(surface)
                .setFlags(flags(name))
                .setRequestedRefreshRate(rate)
                .build();
            return (VirtualDisplay) DisplayManager.class.getMethod("createVirtualDisplay", android.hardware.display.VirtualDisplayConfig.class, android.os.Handler.class, VirtualDisplay.Callback.class)
                .invoke(dm, config, null, null);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            android.util.Log.w("XdesxInjector", "no display at " + rate + " Hz: " + e);
            return null;
        }
    }

    /** Whether to check for a stale letterbox after reattaching a shrinking display. */
    static boolean resize(VirtualDisplay display, int width, int height, int dpi, Surface surface) {
        android.view.Display viewport = display.getDisplay();
        android.graphics.Point size = new android.graphics.Point();
        viewport.getRealSize(size);
        if (!"Xiaomi".equalsIgnoreCase(Build.MANUFACTURER) || !viewport.getName().startsWith(AppDisplay.WINDOW_PREFIX)
                || (size.x == width && size.y == height)) {
            display.resize(width, height, dpi);
            display.setSurface(surface);
            return false;
        }

        // HyperOS can put the live display-change snapshot on the phone. Commit the size
        // while this window's output is off, then attach the new reader to the same display.
        Surface previous = display.getSurface();
        boolean checkLayout = previous != null && surface != null && (size.x > width || size.y > height);
        display.setSurface(null);
        try {
            long deadline = android.os.SystemClock.uptimeMillis() + 300;
            while (viewport.getState() != android.view.Display.STATE_OFF && android.os.SystemClock.uptimeMillis() < deadline)
                android.os.SystemClock.sleep(8);
            display.resize(width, height, dpi);
            deadline = android.os.SystemClock.uptimeMillis() + 300;
            do {
                viewport.getRealSize(size);
                if (size.x == width && size.y == height) break;
                android.os.SystemClock.sleep(8);
            } while (android.os.SystemClock.uptimeMillis() < deadline);
            display.setSurface(surface);
            return checkLayout;
        } catch (RuntimeException failure) {
            display.setSurface(previous);
            throw failure;
        }
    }

    /* A stale Android window needs an actual layout pass with the display on.
     * Only the affected virtual display changes. Never use wm size/reset here:
     * HyperOS can apply the phone's dimensions to the virtual display. */
    static void refreshLayout(VirtualDisplay display, int width, int height, int dpi) {
        android.view.Display viewport = display.getDisplay();
        android.util.DisplayMetrics metrics = new android.util.DisplayMetrics();
        viewport.getRealMetrics(metrics);
        if (viewport.getState() != android.view.Display.STATE_ON || metrics.widthPixels != width
                || metrics.heightPixels != height || metrics.densityDpi != dpi) return;
        // Keep orientation unchanged. Wait for the transition so Android cannot
        // coalesce both resize requests and skip the layout pass.
        int w = width > height ? width : width - 1;
        int h = width > height ? height - 1 : height;
        if (w <= 0 || h <= 0) return;
        android.graphics.Point size = new android.graphics.Point();
        try {
            display.resize(w, h, dpi);
            long deadline = android.os.SystemClock.uptimeMillis() + 64;
            do {
                android.os.SystemClock.sleep(8);
                viewport.getRealSize(size);
                if (size.x == w && size.y == h) return;
            } while (android.os.SystemClock.uptimeMillis() < deadline);
            android.util.Log.w("XdesxInjector", "No layout transition on display " + viewport.getDisplayId());
        } finally {
            display.resize(width, height, dpi);
        }
    }

    /** A context the system takes as the shell package, for services that check the caller's package. */
    static Context shellContext() throws ReflectiveOperationException {
        return new ShellContext(systemContext());
    }

    /** Both hosts have a system ActivityThread, see ShellServer.matchShizukuEnvironment. */
    private static Context systemContext() throws ReflectiveOperationException {
        Class<?> at = Class.forName("android.app.ActivityThread");
        Object thread = at.getMethod("currentActivityThread").invoke(null);
        if (thread == null) thread = at.getMethod("systemMain").invoke(null);
        return (Context) at.getMethod("getSystemContext").invoke(thread);
    }

    private static final class ShellContext extends ContextWrapper {
        ShellContext(Context base) {
            super(base);
        }

        @Override public String getPackageName() {
            return SHELL_PACKAGE;
        }

        @Override public String getOpPackageName() {
            return SHELL_PACKAGE;
        }

        /**
         * The system context would name the package "android", which uid 2000 does not own. As root (Shizuku started
         * in root mode) it is the other way round: uid 0 does not own com.android.shell, and AudioRecord refused
         * REMOTE_SUBMIX, so the wireless display had no sound. Root keeps the system context's own attribution, which
         * records fine (tested on LineageOS 23).
         */
        @TargetApi(Build.VERSION_CODES.S)
        @Override public AttributionSource getAttributionSource() {
            if (Process.myUid() != Process.SHELL_UID) return super.getAttributionSource();
            return new AttributionSource.Builder(Process.myUid()).setPackageName(SHELL_PACKAGE).build();
        }
    }
}
