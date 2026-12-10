package com.termux.x11;

/**
 * How much the audio track holds, in periods: what a stream's latency is made of, since AudioSink writes one guest
 * period at a time and the track is what stands between the guest and the DAC. The app owns this policy because it is
 * the only side that can see the DAC (AudioTrack.getUnderrunCount, getTimestamp); what it decides is how much latency
 * a stream pays to not underrun.
 *
 * <ul>
 *   <li>It starts at the floor and only grows from there, so a stream that never underruns never pays more. The floor
 *       is the period in flight plus two held periods, and at least one native mixer buffer
 *       (PROPERTY_OUTPUT_FRAMES_PER_BUFFER) on top of that: a wakeup that is late by one mixer quantum must not run the
 *       track dry. That is 3 periods, 16 ms, on the phone's speaker at 48 kHz.</li>
 *   <li>An underrun grows it by half again (3, 5, 7 ...) up to the cap, never by one period: one period per underrun
 *       needs a dozen audible dropouts to leave a bad stretch, and every growth is a reset of the guest's queue - a
 *       click of its own.</li>
 *   <li>The cap is CAP_MS. What XDesk reports is this plus the device's own delay (about 25 ms on the speaker here),
 *       and the bar is 75 ms, so the cap has to leave that delay room.</li>
 *   <li>It gives a period back after QUIET_MS with no underrun, and probes the smaller size. An underrun within
 *       PROBE_MS of a shrink is that probe's answer: back to the size that held for a whole quiet window, and never
 *       below it again on this stream. So a phone that needs 27 ms settles there instead of stepping down into the same
 *       underrun every two minutes. The rule this replaces gave one period back per ten quiet minutes and remembered
 *       nothing: one bad start cost eighty minutes of latency.</li>
 * </ul>
 *
 * Plain arithmetic, no Android: lorie-app/src/test/audio checks the policy on a JVM.
 */
final class AudioBuffer {
    /** What the track holds at most: 40 ms at 48 kHz, which with the device's delay stays under the 75 ms bar. */
    static final int CAP_MS = 40;
    /** A period back after two quiet minutes. */
    static final long QUIET_MS = 120_000;
    /** An underrun this soon after a shrink is the shrink's own, not a new stall. */
    static final long PROBE_MS = 60_000;

    private final int period, rate;
    private int floor, periods, capacity, was;
    private long steady, shrunk = -PROBE_MS;

    /** period: the guest's period in frames (xdesk-audiod's contract), nativeFrames: the device's frames per mixer
     *  buffer, 0 when the system does not say. */
    AudioBuffer(int period, int rate, int nativeFrames) {
        this.period = period;
        this.rate = rate;
        // two held periods plus the one in flight, and room for one native mixer buffer under them
        floor = Math.max(3, nativeFrames > 0 ? 2 + (nativeFrames + period - 1) / period : 0);
        periods = capacity = floor;
    }

    /** The periods the track holds now. */
    int periods() {
        return periods;
    }

    /** The track was created (or resized): {@code capacity} periods fit in it and it holds {@code held} now. A device
     *  that gives more than it was asked for (a deep-buffer mixer) has no smaller size: that becomes the floor. */
    void device(int capacity, int held) {
        if (held > periods) floor = periods = held;
        this.capacity = Math.max(held, Math.min(CAP_MS * rate / 1000 / period, capacity));
        periods = Math.max(floor, Math.min(periods, this.capacity));
    }

    /** An underrun at now. Returns true when the track's size has to change. */
    boolean underran(long now) {
        steady = now;
        int next;
        if (now - shrunk <= PROBE_MS) {
            // the probe answered: the size before the shrink held for a whole quiet window, so it is this stream's floor
            floor = Math.max(floor, was);
            next = floor;
        } else {
            next = Math.min(capacity, periods + 1 + periods / 2);
        }
        if (next == periods) return false;
        periods = next;
        return true;
    }

    /** A period back once the track has been quiet for a quiet window. Returns true when its size has to change. */
    boolean settle(long now) {
        if (periods <= floor || now - steady < QUIET_MS) return false;
        was = periods--;
        shrunk = steady = now;
        return true;
    }
}
