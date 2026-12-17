package com.termux.x11;

/** One cold-launch fallback. Only an attached viewer of our phone desktop may be moved.
 * The controller retains the original wired id for its desktop profile and checks it on every step. */
final class WiredViewerRetry {
    enum Step { CANCEL, WAIT_SERVICE, START_PHONE, USE_PHONE, MOVE, FAILED }
    static final long TIMEOUT_MS = 5000;
    private int target = -1;
    private boolean tried;
    private long deadline;

    boolean denied(int id, boolean initial, boolean wired, boolean cold) {
        if (tried || id <= 0 || !initial || !wired || !cold) return false;
        target = id;
        tried = true;
        return true;
    }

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
