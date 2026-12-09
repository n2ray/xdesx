package com.termux.x11.screenshare;

/**
 * ScreenShareSizing.window: the Mac's desktop is the X desktop's own (screen × render/UI); HiDPI whenever twice that
 * still fits the screen's pixels, 1× otherwise; a limit that would shrink HiDPI gives 1× instead. w×h are screen pixels.
 */
public final class SizingCheck {
    static void expect(ScreenShareSizing z, int dw, int dh, int vw, int vh, boolean hidpi) {
        if (z.desktopW != dw || z.desktopH != dh || z.videoW != vw || z.videoH != vh || z.hidpi != hidpi)
            throw new AssertionError("got " + z + ", wanted desktop " + dw + "x" + dh + " video " + vw + "x" + vh
                + (hidpi ? " hidpi" : ""));
    }

    public static void main(String[] a) {
        // HDMI 2560x1600 at UI 200, render 100: desktop 1280x800, HiDPI fills the screen's pixels
        expect(ScreenShareSizing.window(2560, 1600, 200, 100), 1280, 800, 2560, 1600, true);
        // ... render 50: the X desktop is 1280x800 at UI 200, so 640x400 points, under the Mac's 800x600 HiDPI floor and
        // grown to it in the screen's shape: 960x600 points, HiDPI 1920x1200
        expect(ScreenShareSizing.window(2560, 1600, 200, 50), 960, 600, 1920, 1200, true);
        // phone landscape 3016x1440 at UI 100, render 50 (the owner's): 1508x720, HiDPI at the screen's pixels
        expect(ScreenShareSizing.window(3016, 1440, 100, 50), 1508, 720, 3016, 1440, true);
        // UI 133, render 100: HiDPI would be 1.5x the screen: 1x at 3016/1.33
        expect(ScreenShareSizing.window(3016, 1440, 133, 100), 2268, 1082, 2268, 1082, false);
        // UI 133, render 75: the X desktop's 1700x812, 1x
        expect(ScreenShareSizing.window(3016, 1440, 133, 75), 1700, 812, 1700, 812, false);
        // UI 100, render 100: the screen's size, 1x
        expect(ScreenShareSizing.window(2560, 1600, 100, 100), 2560, 1600, 2560, 1600, false);
        // UI 100, render 90: 2304x1440, 1x
        expect(ScreenShareSizing.window(2560, 1600, 100, 90), 2304, 1440, 2304, 1440, false);
        // an X window 1600x1000 X pixels at render 75 is 2133x1333 screen pixels (macScreenPixels); UI 133: 1202x752
        expect(ScreenShareSizing.window(2133, 1333, 133, 75), 1202, 752, 1202, 752, false);
        // of(), the viewer outside xdesx, as before
        expect(ScreenShareSizing.of(ScreenShareSizing.LARGE, 2560, 1600), 1280, 800, 2560, 1600, true);
        expect(ScreenShareSizing.of(ScreenShareSizing.MODERATE, 2560, 1600), 1920, 1200, 1920, 1200, false);
        System.out.println("SizingCheck ok");
    }
}
