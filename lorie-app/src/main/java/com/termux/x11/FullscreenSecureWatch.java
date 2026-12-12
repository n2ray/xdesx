package com.termux.x11;

import android.view.InputWindowHandle;
import android.view.WindowManager;
import android.window.WindowInfosListener;
import java.util.function.Consumer;

/**
 * Whether a secure window is on this display. Observe window flags only: no screen capture and no polling. The system
 * answers a listener once per change of the window list, not per frame, so a change costs one array walk.
 */
final class FullscreenSecureWatch extends WindowInfosListener {
    private final int display;
    private final Consumer<Boolean> changed;
    private Boolean last;

    FullscreenSecureWatch(int display, Consumer<Boolean> changed) {
        this.display = display;
        this.changed = changed;
    }
    synchronized void start() {
        onWindowInfosChanged(register().first, null);
    }
    @Override public synchronized void onWindowInfosChanged(InputWindowHandle[] windows, DisplayInfo[] ignored) {
        boolean secure = false;
        for (InputWindowHandle window : windows) {
            // InputConfig.NOT_VISIBLE = 2. Android puts the WindowManager flag on the window itself, whichever
            // application it belongs to: a secure window is one the system draws without its own pointer.
            if (window.displayId == display && (window.inputConfig & 2) == 0
                    && (window.layoutParamsFlags & WindowManager.LayoutParams.FLAG_SECURE) != 0) {
                secure = true;
                break;
            }
        }
        if (last == null || last != secure) {
            last = secure;
            changed.accept(secure);
        }
    }
}
