package io.github.n2ray.xdesk.input;

/** MacBookPro18,3 tracking-speed .875, reconstructed from the published 16.16 calibration data.
 * Source: github.com/davefano/omarchy-trackpad-plus/blob/34646090e7c516d8a3a801621767b2052f4d3858/tools/macos/profiles/MacBookPro18-3.json
 * Input units are 1/160 physical inch; output is in Mac logical points. */
final class MacTracking {
    private static final double LINEAR = 61604.0 / 65536;
    private static final double CUBIC = Math.pow(9830.0 / 65536, 3);
    private static final double FIRST = 7, SECOND = 17;
    // The tangent line at 7 and the square-root tail at 17 match value and slope.
    private static final double SLOPE = LINEAR + 2 * FIRST + 3 * CUBIC * FIRST * FIRST;
    private static final double AT_FIRST = FIRST * (LINEAR + FIRST + CUBIC * FIRST * FIRST);
    private static final double AT_SECOND = AT_FIRST + (SECOND - FIRST) * SLOPE;

    static float gain(double unitsPerMs) {
        // Continuous 400-CPI reports at the measured 123.4 Hz, normalised to IOHID's 67 Hz.
        // Resolution cancels when converting counts to inches; output calibration is 96 points/in.
        double x = Math.max(0, unitsPerMs) * (1000.0 / 160) * (67.0 / 123.4);
        double ratio;
        if (x <= FIRST) ratio = LINEAR + x + CUBIC * x * x;
        else if (x <= SECOND) ratio = (AT_FIRST + (x - FIRST) * SLOPE) / x;
        else ratio = Math.sqrt(AT_SECOND * (AT_SECOND + 2 * SLOPE * (x - SECOND))) / x;
        return (float) (ratio * (96.0 / 160));
    }
}
