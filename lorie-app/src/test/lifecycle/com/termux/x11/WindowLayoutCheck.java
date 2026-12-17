package com.termux.x11;

/** Reproduce a detached 1504x634 display shrinking to 606x648 while Android
 * keeps the centered 520x634 portrait window at its former position. */
public final class WindowLayoutCheck {
    private static final String WINDOW =
            "  Window #20 Window{abc u0 org.example/.Main}:\n" +
            "    mDisplayId=621 taskId=17\n" +
            "    mAttrs={(0,0)(fillxfill) ty=BASE_APPLICATION fmt=TRANSPARENT}\n" +
            "    mViewVisibility=0x0 mHaveFrame=true\n" +
            "    mFullConfiguration={mBounds=Rect(0, 0 - 606, 648) mWindowingMode=fullscreen}\n" +
            "    mLastReportedConfiguration={mBounds=Rect(492, 0 - 1012, 634) mMaxBounds=Rect(0, 0 - 1504, 634)}\n" +
            "    mHasSurface=true isReadyForDisplay()=true\n" +
            "    Frames: parent=[492,0][1012,634] frame=[492,0][1012,634] last=[492,0][1012,634]\n";

    private static void check(String dump, boolean expected) {
        if (WindowDump.staleFrame(dump, "org.example", 621, 606, 648) != expected)
            throw new AssertionError(dump);
    }

    public static void main(String[] args) {
        check(WINDOW, true);
        // Both resize requests still see Android's original 1504x634 report.
        String intermediate = WINDOW.replace("606, 648", "800, 640");
        if (!WindowDump.staleFrame(intermediate,"org.example",621,800,640))
            throw new AssertionError("intermediate shrink");
        check(WINDOW.replace("492, 0 - 1012, 634", "0, 0 - 606, 648"), false);
        check(WINDOW.replace("621 ", "6210 "), false);
        check(WINDOW.replace("org.example/", "org.example.alt/"), false);
        check(WINDOW.replace("BASE_APPLICATION", "APPLICATION_OVERLAY"), false);
        check(WINDOW.replace("0x0 ", "0x8 "), false);
        check(WINDOW.replace("mHasSurface=true", "mHasSurface=false"), false);
        check(WINDOW.replace("fullscreen", "freeform"), false);
        check(WINDOW.replace("1504, 634", "606, 648"), false);
        check(WINDOW.replace("606, 648", "1504, 634"), false);
        check(WINDOW.replace("frame=[492,0][1012,634]", "frame=[0,0][606,648]"), false);
        check(WINDOW.replace("frame=[492,0][1012,634]", "frame=[43,0][563,648]"), false);
        check(WINDOW.replace("frame=[492,0][1012,634]", "frame=[999999999999,0][1012,634]"), false);
        check(WINDOW.replace("Frames:", "Window #21 Window{abc u0 org.example/.Other}:\n Frames:"), false);
        String vertical = WINDOW.replace("606, 648", "648, 606").replace("1504, 634", "634, 1504")
                .replace("[492,0][1012,634]", "[0,492][634,1012]").replace("492, 0 - 1012, 634", "0, 492 - 634, 1012");
        if (!WindowDump.staleFrame(vertical,"org.example",621,648,606))
            throw new AssertionError("vertical clipping");
    }
}
