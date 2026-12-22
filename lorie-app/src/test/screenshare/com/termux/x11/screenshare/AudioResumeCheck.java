// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

/** A single reader submits each picture before it can process the next queued one. */
public final class AudioResumeCheck {
    private static final long MS = 1_000_000L, T = 10_000 * MS;
    private static final int V = 0xffffe000, A = 0xffffff80;

    private static MediaClock clock() {
        MediaClock c = new MediaClock();
        long ntp = 0x7fffffff00000000L;
        c.video.update(1, ntp, V);
        c.video.update(1, ntp + (1L << 32), V + 24000);
        c.audio.update(2, ntp, A);
        return c;
    }

    private static void check(boolean ok, String why) {
        if (!ok) throw new AssertionError(why);
    }

    private static void playback(int fps, int leadMs, boolean burst) {
        MediaClock c = clock();
        long last = T, period = 1000 * MS / fps, lead = leadMs * MS;
        for (int i = 1; i <= 8 * fps; i++) {
            long capture = T + i * 1000L * MS / fps;
            long now = Math.max(last, capture);
            // Audio observations arrive on a separate thread. A 200 ms notification
            // and continuous playback both begin after one second of silence.
            int start = i < 5 * fps ? fps : 5 * fps;
            if (i >= start && (!burst || i - start <= fps / 5) && (i - start) % (fps / 10) == 0) {
                c.played(2, A + i * 48000 / fps, capture + lead, now);
            }
            long due = c.presentAt(1, V + i * 24000 / fps, now);
            check(due >= now && due - last <= period * 6 / 5 + 4, "hold at " + i);
            check(due - last >= period / 2 - 4, "queue burst at " + i);
            if (i < fps || (burst && i - start >= 2 * fps)) {
                check(due == capture, "silent desktop held at " + i);
            } else if (!burst && i >= 4 * fps) {
                check(Math.abs(due - capture - lead) <= 2, "lost steady sync");
            }
            last = due;
        }
    }

    public static void main(String[] args) {
        for (int fps : new int[]{30, 60, 120}) {
            for (int lead : new int[]{160, 300, 350, 400}) {
                playback(fps, lead, true);
                playback(fps, lead, false);
            }
        }
        MediaClock c = clock();
        c.played(2, A, T + 300 * MS, T);
        check(c.presentAt(1, V, T) == T, "first timestamp");
        // Even a long interval between desktop changes earns only one correction.
        long sparse = T + 450 * MS;
        check(c.presentAt(1, V + 10800, sparse) <= sparse + 10 * MS, "idle credit");
        check(c.presentAt(1, V, sparse) == sparse, "timestamp restart");
        check(c.presentAt(3, V, sparse) == sparse, "unmapped source");
        c.resetPlayout();
        check(c.presentAt(1, V, sparse) == sparse, "old audio after handoff");
        check(c.presentAt(1, V + 480, sparse + 20 * MS) == sparse + 20 * MS, "stale anchor");
    }
}
