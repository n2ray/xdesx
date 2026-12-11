// SPDX-License-Identifier: GPL-3.0-only
package io.github.n2ray.xdesx.input;

/**
 * Wheel steps to the coarse points some targets take instead (macOS Screen Sharing's wheel: a button pulse is one
 * precise scrolling point), whole ones only, the rest kept for the next event. A wheel's own steps, a gesture's
 * fractions and its momentum frames all go through here, so a notch is the same distance whichever way it came.
 */
public final class WheelPoints {
    private final WheelSteps points = new WheelSteps();
    private final int perNotch;

    /** A wheel that takes pointsPerNotch points for one wheel step. */
    public WheelPoints(int pointsPerNotch) {
        perNotch = Math.max(1, pointsPerNotch);
    }

    /** Adds these wheel steps (dy > 0 down, dx > 0 right); true when whole points are ready to send. */
    public boolean add(float dx, float dy) {
        return points.add(dx * perNotch, dy * perNotch);
    }

    public int x() { return points.x(); }
    public int y() { return points.y(); }

    public void clear() { points.clear(); }
}
