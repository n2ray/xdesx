package dev.xdesx.mcplab;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.view.Display;
import android.view.Surface;
import java.lang.reflect.Constructor;
import java.lang.reflect.Method;

// Reuse the installed host's window flags. Never fall back to mirroring display zero.
final class IsolatedDisplay {
    private static final int OWN_FOCUS = 1 << 14, NO_TOP_FOCUS = 1 << 16;
    private static final int REQUIRED = DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY | (1 << 8);

    static Context shell() throws Exception {
        Method method = Class.forName("com.termux.x11.AppDisplay").getDeclaredMethod("shellContext");
        method.setAccessible(true);
        return (Context) method.invoke(null);
    }

    static DisplayManager manager() throws Exception {
        Constructor<DisplayManager> ctor = DisplayManager.class.getDeclaredConstructor(Context.class);
        ctor.setAccessible(true);
        return ctor.newInstance(shell());
    }

    // Android 17 exposes these two flags only to the shell. Validate both on the returned display.
    @android.annotation.SuppressLint("WrongConstant")
    static VirtualDisplay create(String name, int width, int height, int dpi, Surface surface) throws Exception {
        Class<?> host = Class.forName("com.termux.x11.AppDisplay");
        Method flags = host.getDeclaredMethod("flags", String.class);
        flags.setAccessible(true);
        int bits = (int) flags.invoke(null, name);
        if ((bits & REQUIRED) != REQUIRED) throw new IllegalStateException();
        int expected = Display.class.getField("FLAG_OWN_FOCUS").getInt(null)
                     | Display.class.getField("FLAG_STEAL_TOP_FOCUS_DISABLED").getInt(null);
        VirtualDisplay display = manager().createVirtualDisplay(name, width, height, dpi, surface,
                bits | OWN_FOCUS | NO_TOP_FOCUS);
        int id = display.getDisplay().getDisplayId();
        if (id <= 0 || Integer.bitCount(expected) != 2 || (display.getDisplay().getFlags() & expected) != expected) {
            display.release();
            throw new IllegalStateException();
        }
        // As on the desktop's own windows, so that a later move there changes nothing for the app.
        Method orientation = host.getDeclaredMethod("followWindowOrientation", int.class);
        orientation.setAccessible(true);
        orientation.invoke(null, id);
        return display;
    }
}
