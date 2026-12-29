// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.content.Context;
import android.content.SharedPreferences;

/** Independent opt-ins. The Mac mode is negotiated only after a working 60 Hz session. */
public final class MacPerformance {
    public static final String LOW_DELAY="mac-low-delay", WINDOW="mac-window-rate",
            SOURCE="mac-source-rate", DIRECT="mac-direct-window";
    public final boolean lowDelay, window, source, direct;

    public MacPerformance(boolean lowDelay, boolean window, boolean source, boolean direct) {
        this.lowDelay=lowDelay;
        this.window=window;
        this.source=source;
        this.direct=direct;
    }

    public static MacPerformance read(Context context) {
        SharedPreferences p=context.getSharedPreferences("desktop-graphics",Context.MODE_PRIVATE);
        return new MacPerformance(p.getBoolean(LOW_DELAY,false),p.getBoolean(WINDOW,false),
                p.getBoolean(SOURCE,false),p.getBoolean(DIRECT,false));
    }
}
