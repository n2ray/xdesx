package android.os;

import java.util.ArrayList;
import java.util.List;

/** Runs what was posted when the test moves SystemClock on. */
public class Handler {
    private static final class Timer { Runnable run; long at; }
    private static final List<Timer> timers = new ArrayList<>();

    public Handler(Looper looper) { }
    public boolean postDelayed(Runnable r, long delay) {
        Timer t = new Timer();
        t.run = r;
        t.at = SystemClock.now + delay;
        return timers.add(t);
    }
    public void removeCallbacks(Runnable r) { timers.removeIf(t -> t.run == r); }
    public static void advance(long ms) {
        for (long end = SystemClock.now + ms; SystemClock.now < end; ) {
            SystemClock.now++;
            for (Timer t : new ArrayList<>(timers)) if (t.at <= SystemClock.now && timers.remove(t)) t.run.run();
        }
    }
}
