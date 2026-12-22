// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

/** Exercise the video deadline with a 200 ms audio queue, including an already parked picture. */
public final class DragTimingCheck {
    private static final long MS = 1_000_000L;

    private static void expect(long got, long want) {
        if (got != want) throw new AssertionError("deadline " + got + " expected " + want);
    }

    public static void main(String[] args) {
        MediaClock clock = new MediaClock();
        long t = System.nanoTime();
        long due = t + 200 * MS;
        clock.video.update(1, 1L << 32, 0);
        clock.video.update(1, 2L << 32, 24000);
        clock.audio.update(2, 1L << 32, 0);
        clock.audio.update(2, 2L << 32, 48000);
        expect(clock.presentAt(1, 24000, t), t);
        // Acquire the audio clock before testing a drag on a parked picture.
        for (int i = 0; i <= 60; i++) {
            long frame = t + i * 20 * MS;
            clock.played(2, 48000 + i * 960, frame + 200 * MS, frame);
            due = clock.presentAt(1, 24000 + i * 480, frame);
        }
        t += 1200 * MS;
        expect(due, t + 200 * MS);
        clock.pointer(0, 0, 0, t);
        clock.pointer(1, 5, 6, t);
        clock.pointer(1, 5, 6, t);
        clock.pointer(0, 5, 6, t);
        expect(clock.videoDeadline(t, due), due);
        clock.pointer(1, 5, 6, t);
        clock.pointer(1, 6, 6, t + 10 * MS);
        expect(clock.videoDeadline(t, due), t);
        // Long, continuous motion refreshes the deadline.
        for (int i = 1; i <= 60; i++) {
            long frame = t + i * 16 * MS;
            clock.pointer(1, 6 + i, 6, frame);
            expect(clock.videoDeadline(frame, frame + 200 * MS), frame);
        }
        long end = t + 960 * MS;
        clock.pointer(0, 66, 6, end);
        for (int i = 0; i <= 1500; i += 10) {
            long frame = end + i * MS;
            long lead = Math.min(200, Math.max(0, (i - 200) / 5));
            expect(clock.videoDeadline(frame, frame + 200 * MS), frame + lead * MS);
            expect(clock.videoDeadline(frame, frame), frame);
        }
        // A new connection has an independent audio clock and no inherited interaction.
        expect(new MediaClock().videoDeadline(t, due), due);
    }
}
