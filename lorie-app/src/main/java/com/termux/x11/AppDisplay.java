package com.termux.x11;

import androidx.annotation.RequiresApi;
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
    /** The screen of an agent's session, see OpenWorker: nobody sees it and it leaves the focus alone. */
    static final String AGENT_PREFIX = WINDOW_PREFIX + "dev.xdesx.agent/";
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
     * presentations there. Android 17 editors share focus to keep a single phone IME owner.
     */
    private static int flags(String name) {
        int f = DisplayManager.VIRTUAL_DISPLAY_FLAG_PUBLIC | DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY | FLAG_SUPPORTS_TOUCH;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            f |= FLAG_TRUSTED | FLAG_OWN_DISPLAY_GROUP | FLAG_ALWAYS_UNLOCKED | FLAG_TOUCH_FEEDBACK_DISABLED;
        }
        if (name.startsWith(AppDisplay.WINDOW_PREFIX) || PHONE_DESKTOP.equals(name)) f |= FLAG_DESTROY_CONTENT_ON_REMOVAL;
        if (name.startsWith(AppDisplay.WINDOW_PREFIX) && Build.VERSION.SDK_INT >= 34) {
            boolean mac = name.endsWith("/" + XdesxMacActivity.class.getName());
            if (!KeyRoute.sharedEditorFocus(Build.VERSION.SDK_INT, mac)) f |= 1 << 14; // OWN_FOCUS
            if (mac) f |= 1 << 16; // STEAL_TOP_FOCUS_DISABLED requires OWN_FOCUS
        }
        if (name.startsWith(AGENT_PREFIX)) f |= 1 << 14 | 1 << 16; // OWN_FOCUS, STEAL_TOP_FOCUS_DISABLED
        if (name.startsWith(AppDisplay.WINDOW_PREFIX)) f |= resizeWithoutAnimation();
        return f;
    }

    /**
     * HyperOS animates a resize of a display with a screenshot of it, which can flash on the phone (ResizeStep). A
     * display with this flag of theirs asks for no change transition itself (MiuiOrientationImpl.skipChangeTransition),
     * but the display update still starts one, so the flag alone is not enough. Its orientation is fixed anyway, see
     * followWindowOrientation. VIRTUAL_DISPLAY_FLAG_NO_ANIMATION does not help, Android 17 uses that bit for content
     * mode switches. Looked up by name because other systems may use the bit for something else.
     */
    private static int resizeWithoutAnimation() {
        try {
            return DisplayManager.class.getField("VIRTUAL_DISPLAY_FLAG_DISABLE_FOLLOW_SENSOR_ROTATION").getInt(null);
        } catch (ReflectiveOperationException | RuntimeException e) {
            return 0;
        }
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

    /** Whether apps on it can open and take input while the keyboard stays where the user is. */
    static boolean leavesFocus(android.view.Display display) {
        int both = 1 << 11 | 1 << 12; // Display.FLAG_OWN_FOCUS, FLAG_STEAL_TOP_FOCUS_DISABLED
        return (display.getFlags() & both) == both;
    }

    static DisplayManager manager() throws ReflectiveOperationException {
        Constructor<DisplayManager> c = DisplayManager.class.getDeclaredConstructor(Context.class);
        c.setAccessible(true);
        return c.newInstance(shellContext());
    }

    /** Throws IllegalStateException with the reason, which Binder carries back to xdesx. */
    static VirtualDisplay create(String name, int width, int height, int dpi, Surface surface, float refreshRate) {
        try {
            DisplayManager dm = manager();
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

    /** Two sizes set at once are one resize to the window manager: wait until it has the first. */
    private static void awaitWindowManager(int display, int width, int height) {
        try {
            Object wm = DensityOverride.windowManager();
            java.lang.reflect.Method size = wm.getClass().getMethod("getInitialDisplaySize", int.class, android.graphics.Point.class);
            android.graphics.Point seen = new android.graphics.Point();
            for (long end = android.os.SystemClock.uptimeMillis() + 200; android.os.SystemClock.uptimeMillis() < end; android.os.SystemClock.sleep(4)) {
                size.invoke(wm, display, seen);
                if (seen.equals(width, height)) return;
            }
        } catch (ReflectiveOperationException | RuntimeException e) {
            android.util.Log.w("Xdesx", "window manager size of " + display, e);
        }
    }

    static void resize(VirtualDisplay display, int width, int height, int dpi, Surface surface) {
        // On HyperOS an OFF display can keep the previous letterbox even
        // after its task accepts the new bounds. Hand the live app directly
        // to the next reader, then commit the final dimensions.
        if (surface != null && "Xiaomi".equalsIgnoreCase(Build.MANUFACTURER)
                && display.getDisplay().getName().startsWith(WINDOW_PREFIX)) {
            Surface previous = display.getSurface();
            if (previous != null && previous != surface) {
                display.setSurface(surface);
                try {
                    android.graphics.Point now = new android.graphics.Point();
                    display.getDisplay().getRealSize(now);
                    int[] between = ResizeStep.between(now.x, now.y, width, height);
                    if (between != null) {
                        display.resize(between[0], between[1], dpi);
                        awaitWindowManager(display.getDisplay().getDisplayId(), between[0], between[1]);
                    }
                    display.resize(width, height, dpi);
                } catch (RuntimeException failure) {
                    display.setSurface(previous);
                    throw failure;
                }
                return;
            }
        }
        display.resize(width, height, dpi);
        display.setSurface(surface);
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
        @RequiresApi(Build.VERSION_CODES.S)
        @Override public AttributionSource getAttributionSource() {
            if (Process.myUid() != Process.SHELL_UID) return super.getAttributionSource();
            return new AttributionSource.Builder(Process.myUid()).setPackageName(SHELL_PACKAGE).build();
        }
    }
}
