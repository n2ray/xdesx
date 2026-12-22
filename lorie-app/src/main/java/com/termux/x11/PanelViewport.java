package com.termux.x11;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Only undo the centred, single-axis inset predicted by the physical DPI.
 * DisplayInfo may already expose corrected (square) DPI. Use the actual external
 * input viewport and reject unknown dump formats, overrides and rotation. */
final class PanelViewport {
    private static final Pattern VIEW = Pattern.compile("DisplayViewport\\{([^{}]*)\\}");
    private static final Pattern FIELDS = Pattern.compile(
        "type=EXTERNAL, valid=true, isActive=true, displayId=(\\d+), uniqueId='(local:\\d+)', " +
        ".*?orientation=0, .*?xDpi=([0-9.]+), yDpi=([0-9.]+), " +
        "logicalFrame=Rect\\(0, 0 - (\\d+), (\\d+)\\), " +
        "physicalFrame=Rect\\((\\d+), (\\d+) - (\\d+), (\\d+)\\), " +
        "deviceWidth=(\\d+), deviceHeight=(\\d+)");
    final int width, height, left, top, right, bottom;

    private PanelViewport(Matcher m) {
        width = Integer.parseInt(m.group(5));
        height = Integer.parseInt(m.group(6));
        left = Integer.parseInt(m.group(7));
        top = Integer.parseInt(m.group(8));
        right = Integer.parseInt(m.group(9));
        bottom = Integer.parseInt(m.group(10));
    }

    static PanelViewport squeezed(String dump, int display, String unique) {
        if (display <= 0 || unique == null) return null;
        Matcher views = VIEW.matcher(dump);
        while (views.find()) {
            Matcher m = FIELDS.matcher(views.group(1));
            if (!m.matches() || !unique.equals(m.group(2)) || !Integer.toString(display).equals(m.group(1))) continue;
            try {
                PanelViewport v = new PanelViewport(m);
                if (v.width != Integer.parseInt(m.group(11)) || v.height != Integer.parseInt(m.group(12))) return null;
                double x = Double.parseDouble(m.group(3)), y = Double.parseDouble(m.group(4));
                if (x > 0 && y > 0 && Double.isFinite(x) && Double.isFinite(y) && v.matches(x, y)) return v;
            } catch (NumberFormatException ignored) { }
            return null;
        }
        return null;
    }

    private boolean matches(double x, double y) {
        int w = right - left, h = bottom - top;
        if (w <= 0 || h <= 0 || right > width || bottom > height) return false;
        if (x > y * 1.025)
            return w == width && top > 0 && top == (height - h) / 2 && Math.abs(h - height * y / x) <= 1;
        if (y > x * 1.025)
            return h == height && left > 0 && left == (width - w) / 2 && Math.abs(w - width * x / y) <= 1;
        return false;
    }
}
