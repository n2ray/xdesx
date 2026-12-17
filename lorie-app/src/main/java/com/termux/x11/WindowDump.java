package com.termux.x11;

/** Reads the text of `dumpsys window windows`. Its format is not an API, so both answers are best effort. */
final class WindowDump {
    private WindowDump() { }

    private static final java.util.regex.Pattern FRAME = java.util.regex.Pattern.compile(
            " frame=\\[([0-9]+),([0-9]+)\\]\\[([0-9]+),([0-9]+)\\]");
    private static final java.util.regex.Pattern MAX_BOUNDS = java.util.regex.Pattern.compile(
            "mMaxBounds=Rect\\(0, 0 - ([0-9]+), ([0-9]+)\\)");

    private static boolean clippedOldLayout(String previous, String frames, int w, int h) {
        // Several resizes can finish before the app catches up. The last bounds
        // Android sent to the app can be older than the preceding desktop size.
        java.util.regex.Matcher max = MAX_BOUNDS.matcher(previous), frame = FRAME.matcher(frames);
        if (!max.find() || !frame.find()) return false;
        try {
            int oldW = Integer.parseInt(max.group(1)), oldH = Integer.parseInt(max.group(2));
            int x = Integer.parseInt(frame.group(1)), y = Integer.parseInt(frame.group(2));
            int r = Integer.parseInt(frame.group(3)), b = Integer.parseInt(frame.group(4));
            return x < r && y < b && r <= oldW && b <= oldH
                    && ((x > 0 && r > w) || (y > 0 && b > h))
                    && previous.contains("mBounds=Rect(" + x + ", " + y + " - " + r + ", " + b + ")");
        } catch (NumberFormatException ignored) {
            return false;
        }
    }

    /** HyperOS can update the task bounds but leave the app window in its
     * old letterbox. Unknown formats and legitimate in-bounds bars are inert. */
    static boolean staleFrame(String dump, String pkg, int display, int w, int h) {
        String current = "mBounds=Rect(0, 0 - " + w + ", " + h + ")";
        String previous = "", frames = "";
        boolean app = false, target = false, base = false, visible = false, ready = false, updated = false;
        for (String line : (dump + "\n  Window #end").split("\n")) {
            String t = line.trim();
            if (t.startsWith("Window #")) {
                if (app && target && base && visible && ready && updated && clippedOldLayout(previous, frames, w, h))
                    return true;
                app = t.contains(" " + pkg + "/");
                target = base = visible = ready = updated = false;
                previous = frames = "";
            } else if (app) {
                if (t.startsWith("mDisplayId=" + display + " ")) target = true;
                if (t.contains("ty=BASE_APPLICATION")) base = true;
                if (t.startsWith("mViewVisibility=0x0 ")) visible = true;
                if (t.contains("mHasSurface=true isReadyForDisplay()=true")) ready = true;
                if (t.startsWith("mFullConfiguration="))
                    updated = t.contains(current) && t.contains("mWindowingMode=fullscreen");
                if (t.startsWith("mLastReportedConfiguration=")) previous = t;
                if (t.startsWith("Frames:")) frames = t;
            }
        }
        return false;
    }

    private interface BlockTest {
        boolean matches(String header, String flagsAndType);
    }

    /** Returns the header of the first window on this display that passes, or null. */
    private static String find(String dump, int display, BlockTest test) {
        String header = null;
        boolean onDisplay = false;
        StringBuilder attrs = new StringBuilder();
        String want = "mDisplayId=" + display + " ";
        for (String line : (dump + "\n  Window #end").split("\n")) {
            String t = line.trim();
            if (t.startsWith("Window #")) {
                if (header != null && onDisplay && test.matches(header, attrs.toString())) return header;
                header = t;
                onDisplay = false;
                attrs.setLength(0);
            } else if (t.contains(want)) {
                onDisplay = true;
            } else if (t.contains("ty=") || t.contains("fl=")) {
                attrs.append(t).append(' ');
            }
        }
        return null;
    }

    static String findPresentation(String dump, int display) {
        return find(dump, display, (header, attrs) -> attrs.contains("ty=PRESENTATION") || attrs.contains("ty=PRIVATE_PRESENTATION"));
    }

    /** Where the input method's own area begins on this display, -1 while it is not showing. */
    static int imeTop(String dump, int display) {
        String want = "mDisplayId=" + display + " ";
        boolean ime = false, onDisplay = false, visible = false, ready = false;
        int top = -1;
        for (String line : (dump + "\n  Window #end").split("\n")) {
            String t = line.trim();
            if (t.startsWith("Window #")) {
                if (ime && onDisplay && visible && ready) return top;
                ime = t.contains(" InputMethod}");
                onDisplay = visible = ready = false;
                top = -1;
            } else if (ime) {
                if (t.contains(want)) onDisplay = true;
                if (t.startsWith("mViewVisibility=0x0 ")) visible = true;
                if (t.contains("isReadyForDisplay()=true")) ready = true;
                int region = t.indexOf("touchable region=SkRegion((");
                if (region >= 0) top = secondNumber(t.substring(region + 27));
            }
        }
        return -1;
    }

    private static int secondNumber(String list) {
        String[] parts = list.split("[,)]");
        try {
            return parts.length > 1 ? Integer.parseInt(parts[1].trim()) : -1;
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    /** Whether a window of this package on this display has the KEEP_SCREEN_ON flag. */
    static boolean hasKeepScreenOn(String dump, final String pkg, int display) {
        return find(dump, display, (header, attrs) -> header.contains(" " + pkg + "/") && attrs.contains("KEEP_SCREEN_ON")) != null;
    }
}
