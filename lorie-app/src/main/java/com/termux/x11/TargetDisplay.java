package com.termux.x11;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.view.Display;

/**
 * Which display xdesx uses, decided only here: a display on a cable, then the wireless display while xdesx streams one
 * (WirelessDisplay), then another real external display, otherwise the car's screen. Every other
 * display is ignored, among them Android Auto's own virtual displays (maps, toolbars, the dashboard), screen recording
 * and casting.
 *
 * The car's display is the one CarActivity is on, as it reports itself: Android Auto makes a virtual display just for it
 * and its id changes on every connection.
 */
public final class TargetDisplay {
    /** Display.TYPE_EXTERNAL, TYPE_WIFI and TYPE_OVERLAY, hidden. */
    private static final int TYPE_EXTERNAL = 2, TYPE_WIFI = 3, TYPE_OVERLAY = 4;

    private TargetDisplay() { }

    /** A real external display if there is one, otherwise the car's, otherwise null. */
    static Display find(DisplayManager dm) {
        Display real = real(dm);
        return real != null ? real : car(dm);
    }

    /** The first real external display, or null. */
    public static Display real(DisplayManager dm) {
        for (Display d : dm.getDisplays()) if (isReal(d)) return d;
        return null;
    }

    /** The display CarActivity is on, while it is there and the display exists. */
    static Display car(DisplayManager dm) {
        int id = CarActivity.displayId();
        return id == Display.INVALID_DISPLAY ? null : dm.getDisplay(id);
    }

    static boolean isCar(Display d) {
        return d != null && d.getDisplayId() == CarActivity.displayId();
    }

    /**
     * Where the desktop window may be: the phone, where the system moves it when its display goes, the display xdesx uses,
     * the car's, and the one xdesx made for apps on the car. See MainActivity.displayAllowed.
     */
    static boolean allowsDesktop(Context c, int id) {
        if (id == Display.DEFAULT_DISPLAY || id == CarActivity.displayId() || id == AppSession.get(c).appDisplayId()) return true;
        Display target = find(c.getSystemService(DisplayManager.class));
        return target != null && target.getDisplayId() == id;
    }

    static boolean isWired(Display d) {
        if (!isReal(d)) return false;
        try {
            return (Integer) Display.class.getMethod("getType").invoke(d) == TYPE_EXTERNAL;
        } catch (ReflectiveOperationException | RuntimeException e) {
            return false;
        }
    }

    /**
     * HDMI or DisplayPort, also wireless and simulated displays. Not the phone, not the car, not virtual, and not a second
     * built-in screen: a cover screen or the other half of a foldable is TYPE_INTERNAL.
     */
    static boolean isReal(Display d) {
        if (d == null || d.getDisplayId() == Display.DEFAULT_DISPLAY || isCar(d)) return false;
        // Another app's private display (Android Auto's "Dashboard", a cast session's) is not one the desktop may use:
        // nothing but its owner can show a window there, and its presentation flag made it look like a monitor.
        if ((d.getFlags() & Display.FLAG_PRIVATE) != 0) return false;
        try {
            int type = (Integer) Display.class.getMethod("getType").invoke(d);
            return type == TYPE_EXTERNAL || type == TYPE_WIFI || type == TYPE_OVERLAY;
        } catch (ReflectiveOperationException | RuntimeException e) {
            // Type unknown: the system marks external displays as meant for presentations, built-in ones not
            return (d.getFlags() & Display.FLAG_PRESENTATION) != 0;
        }
    }
}
