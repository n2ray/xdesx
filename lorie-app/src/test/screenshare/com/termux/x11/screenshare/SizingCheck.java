package com.termux.x11.screenshare;

/**
 * ScreenShareSizing.window: the UI size alone decides the Mac's desktop (screen / (UI/100)); the render % only the
 * density: 100 HiDPI (video twice the desktop), below 100 1× (video the desktop's size). Limits as for of().
 */
public final class SizingCheck {
    static void expect(ScreenShareSizing z, int dw, int dh, int vw, int vh, boolean hidpi) {
        if (z.desktopW != dw || z.desktopH != dh || z.videoW != vw || z.videoH != vh || z.hidpi != hidpi)
            throw new AssertionError("got " + z + ", wanted desktop " + dw + "x" + dh + " video " + vw + "x" + vh
                + (hidpi ? " hidpi" : ""));
    }

    public static void main(String[] a) {
        // HDMI 2560x1600 at UI 200: the same desktop at any render %, HiDPI only at 100
        expect(ScreenShareSizing.window(2560, 1600, 200, 100), 1280, 800, 2560, 1600, true);
        expect(ScreenShareSizing.window(2560, 1600, 200, 50), 1280, 800, 1280, 800, false);
        // phone landscape 3016x1440 at UI 133: 1x is 3016/1.33 x 1440/1.33
        expect(ScreenShareSizing.window(3016, 1440, 133, 75), 2268, 1082, 2268, 1082, false);
        // ... HiDPI would be 4535 wide: the Mac's 3840 limit shrinks desktop and video by one factor, still 2:1
        ScreenShareSizing z = ScreenShareSizing.window(3016, 1440, 133, 100);
        expect(z, 1920, 916, 3840, 1832, true);
        if (!z.limited) throw new AssertionError("not limited: " + z);
        // UI 100 at render 100: twice the screen, the limits decide (2160 high)
        expect(ScreenShareSizing.window(2560, 1600, 100, 100), 1728, 1080, 3456, 2160, true);
        // UI 100 below render 100: the screen's size, 1x
        expect(ScreenShareSizing.window(2560, 1600, 100, 90), 2560, 1600, 2560, 1600, false);
        // an X window (X pixels, render already in them) on a desktop at render 75: 1x
        expect(ScreenShareSizing.window(1600, 1000, 133, 75), 1204, 752, 1204, 752, false);
        // of(), the viewer outside xdesx, as before
        expect(ScreenShareSizing.of(ScreenShareSizing.LARGE, 2560, 1600), 1280, 800, 2560, 1600, true);
        expect(ScreenShareSizing.of(ScreenShareSizing.MODERATE, 2560, 1600), 1920, 1200, 1920, 1200, false);
        System.out.println("SizingCheck ok");
    }
}
