package com.termux.x11;

/** Prepare an attached viewer on the phone for a wired move. A start without any viewer, also when the
 * display is plugged in later, and a viewer lost during reconnection each get one attempt. A physical disconnect resets that connection. */
final class WiredViewerRetry {
    enum Step { CANCEL, WAIT_SERVICE, START_PHONE, USE_PHONE, MOVE, FAILED }
    static final long TIMEOUT_MS = 5000;
    private int target = -1;
    private int coldAttempt = -1;
    private int restored = -1;
    private long deadline;
    private int movingTask = -1;

    void moving(int task) { movingTask = task; }
    void clearMove() { movingTask = -1; }
    boolean accepts(int task, int actual, int selected, boolean attached) {
        return attached && selected > 0 && selected == actual && (movingTask < 0 || task == movingTask);
    }

    boolean denied(int id, boolean wired, boolean cold) {
        if (pending() || coldAttempt == id || id <= 0 || !wired || !cold) return false;
        coldAttempt = id;
        deadline = 0;
        target = id;
        return true;
    }

    // A cached phone route is not proof that its viewer survived a display change.
    boolean restoreMissing(int id, boolean wired, int phone, int active) {
        if (pending() || restored == id || id <= 0 || !wired ||
                phone <= 0 || active != phone || id == phone) return false;
        restored = target = id;
        deadline = 0;
        return true;
    }

    void disconnected(int id) {
        if (coldAttempt == id) coldAttempt = -1;
        if (restored == id) restored = -1;
    }

    void cancel() { finish(Step.CANCEL); }

    boolean pending() { return target > 0; }
    boolean targets(int id) { return pending() && id == target; }

    Step next(int selected, boolean controller, boolean phone, boolean attached, long now) {
        if (!targets(selected)) return finish(Step.CANCEL);
        // Initial pairing can take arbitrarily long. Start the timeout with the actual attempt.
        if (deadline != 0 && now >= deadline) return finish(Step.FAILED);
        if (!controller) return Step.WAIT_SERVICE;
        if (deadline == 0) {
            deadline = now + TIMEOUT_MS;
            if (!phone) return Step.START_PHONE;
        }
        if (!phone) return finish(Step.FAILED);
        return attached ? finish(Step.MOVE) : Step.USE_PHONE;
    }

    private Step finish(Step result) {
        target = -1;
        return result;
    }
}
