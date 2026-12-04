package com.termux.x11.screenshare;

/** ScreenShareSizing.window: the screen's UI size picks the tier, its render % shrinks desktop and video alike. */
public final class SizingCheck {
    static void expect(ScreenShareSizing z, int dw, int dh, int vw, int vh, boolean hidpi) {
        if (z.desktopW != dw || z.desktopH != dh || z.videoW != vw || z.videoH != vh || z.hidpi != hidpi)
            throw new AssertionError("got " + z + ", wanted desktop " + dw + "x" + dh + " video " + vw + "x" + vh
                + (hidpi ? " hidpi" : ""));
    }

    public static void main(String[] a) {
        // 跟随桌面 (0): 100 native, 133 moderate, 167 and 200 HiDPI
        expect(ScreenShareSizing.window(0, 2560, 1600, 100, 100), 2560, 1600, 2560, 1600, false);
        expect(ScreenShareSizing.window(0, 2560, 1600, 133, 100), 1920, 1200, 1920, 1200, false);
        expect(ScreenShareSizing.window(0, 2560, 1600, 167, 100), 1280, 800, 2560, 1600, true);
        expect(ScreenShareSizing.window(0, 2560, 1600, 200, 100), 1280, 800, 2560, 1600, true);
        // render 50 %: half each side, HiDPI still exactly 2:1
        expect(ScreenShareSizing.window(0, 2560, 1600, 133, 50), 960, 600, 960, 600, false);
        expect(ScreenShareSizing.window(0, 2560, 1600, 200, 50), 640, 400, 1280, 800, true);
        // a choice for the Mac wins over the screen: 1 moderate, 2 large, 3 1×
        expect(ScreenShareSizing.window(3, 2560, 1600, 200, 100), 2560, 1600, 2560, 1600, false);
        expect(ScreenShareSizing.window(1, 2560, 1600, 100, 100), 1920, 1200, 1920, 1200, false);
        expect(ScreenShareSizing.window(2, 2560, 1600, 100, 100), 1280, 800, 2560, 1600, true);
        // the phone in landscape at 133: no longer its 3200 native pixels
        expect(ScreenShareSizing.window(0, 3200, 1440, 133, 100), 2400, 1080, 2400, 1080, false);
        // of() as before
        expect(ScreenShareSizing.of(ScreenShareSizing.LARGE, 2560, 1600), 1280, 800, 2560, 1600, true);
        System.out.println("SizingCheck ok");
    }
}
