// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.content.Context;
import android.content.SharedPreferences;

/** Independent opt-ins. The Mac mode is negotiated only after a working 60 Hz session. */
public final class MacPerformance {
    public static final String LOW_DELAY="mac-low-delay", WINDOW="mac-window-rate",
            SOURCE="mac-source-rate", DIRECT="mac-direct-window";
    static final String FAST_AUDIO="mac-fast-audio", INTERACTIVE_VIDEO="mac-interactive-video";
    public final boolean lowDelay, window, source, direct;
    final boolean fastAudio, interactiveVideo, splitAudio, nativeAudio, catchUp;

    public MacPerformance(boolean lowDelay, boolean window, boolean source, boolean direct) {
        this(lowDelay,window,source,direct,false,false);
    }

    MacPerformance(boolean lowDelay, boolean window, boolean source, boolean direct,
                   boolean fastAudio, boolean interactiveVideo) {
        this(lowDelay,window,source,direct,fastAudio,interactiveVideo,false,false);
    }

    MacPerformance(boolean lowDelay, boolean window, boolean source, boolean direct,
                   boolean fastAudio, boolean interactiveVideo, boolean split, boolean useNative) {
        this(lowDelay,window,source,direct,fastAudio,interactiveVideo,split,useNative,false);
    }

    MacPerformance(boolean lowDelay, boolean window, boolean source, boolean direct,
                   boolean fastAudio, boolean interactiveVideo, boolean split, boolean useNative,
                   boolean tempo) {
        this.splitAudio=lowDelay && split;
        this.catchUp=splitAudio && tempo;
        this.nativeAudio=splitAudio && useNative;
        this.fastAudio=lowDelay && fastAudio;
        this.interactiveVideo=(this.fastAudio || splitAudio) && interactiveVideo;
        this.lowDelay=lowDelay;
        this.window=window;
        this.source=source;
        this.direct=direct;
    }

    public static MacPerformance read(Context context) {
        SharedPreferences p=context.getSharedPreferences("desktop-graphics",Context.MODE_PRIVATE);
        return new MacPerformance(p.getBoolean(LOW_DELAY,false),p.getBoolean(WINDOW,false),
                p.getBoolean(SOURCE,false),p.getBoolean(DIRECT,false),
                p.getBoolean(FAST_AUDIO,false),p.getBoolean(INTERACTIVE_VIDEO,false),
                p.getBoolean("mac-split-audio",false),p.getBoolean("mac-native-audio",false),
                p.getBoolean("mac-pcm-catchup",false));
    }
}
