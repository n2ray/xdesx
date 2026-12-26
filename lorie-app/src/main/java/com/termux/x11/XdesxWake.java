package com.termux.x11;

import android.content.Context;
import android.os.PowerManager;
import android.util.Log;

import java.util.EnumSet;

/**
 * The one reason the phone's CPU is kept awake, and by whom.
 *
 * <p>A desktop in the background needs no wake lock: Android's own foreground service keeps the process alive, and
 * programs' timers run when the CPU wakes for anything else. Holding the CPU awake for a screen nobody sees is how a
 * closed screen becomes "30% overnight" (survey 8.4, risk 2). So nothing here is held while the desktop merely runs;
 * only what cannot be interrupted is: an install or an update writing to disk, a download finishing, sound that is
 * playing, and the user's own keep-awake switch for SSH (LinuxService's notification).
 *
 * <p>Named rather than counted so that "why is this phone awake" has one answer: {@code dumpsys power} lists
 * {@code xdesx:work}, and the acceptance script asserts it is absent with the screen off.
 */
final class XdesxWake {
    private static final String TAG = "XdesxWake";
    private static final String NAME = "xdesx:work";
    /** A reason cannot be left on by a bug for longer than this without being renewed (a stuck transfer, a stuck tone). */
    private static final long MAX_HOLD_MS = 60 * 60 * 1000L;

    enum Reason { INSTALL, TRANSFER, UPDATE, AUDIO, AGENT, KEEP_AWAKE }

    private static final EnumSet<Reason> reasons = EnumSet.noneOf(Reason.class);
    private static PowerManager.WakeLock lock;

    private XdesxWake() { }

    static synchronized void on(Context c, Reason r) {
        reasons.add(r);
        acquire(c);
    }

    static synchronized void off(Context c, Reason r) {
        reasons.remove(r);
        if (reasons.isEmpty() && lock != null && lock.isHeld()) {
            lock.release();
            Log.i(TAG, "released");
        }
    }

    /** Off for every reason (the session ended): nothing may keep the phone up afterwards. */
    static synchronized void clear() {
        reasons.clear();
        if (lock != null && lock.isHeld()) lock.release();
    }

    static synchronized boolean held(Reason r) { return reasons.contains(r); }

    /** "install,audio" or "" when nothing holds it: what a check reads. */
    static synchronized String names() {
        if (reasons.isEmpty()) return "";
        StringBuilder sb = new StringBuilder();
        for (Reason r : reasons) {
            if (sb.length() > 0) sb.append(',');
            sb.append(r.name().toLowerCase(java.util.Locale.ROOT));
        }
        return sb.toString();
    }

    private static void acquire(Context c) {
        if (lock == null) {
            lock = c.getApplicationContext().getSystemService(PowerManager.class)
                    .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, NAME);
            lock.setReferenceCounted(false);
        }
        // Renewed on every reason: a finished install must not leave an hour-long hold behind
        lock.acquire(MAX_HOLD_MS);
        Log.i(TAG, "holding for " + names());
    }
}
