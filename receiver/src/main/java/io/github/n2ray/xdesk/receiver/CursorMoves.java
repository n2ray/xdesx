package io.github.n2ray.xdesk.receiver;

/** Collapse a burst before it reaches the main thread. A hide, shape change or
 * new session must stay in order with the positions on both sides of it. */
final class CursorMoves {
    interface Target { void place(float x, float y, boolean shown); }
    private final Target target;
    private Move pending;

    CursorMoves(Target target) { this.target = target; }

    private final class Move implements Runnable {
        float x, y;
        boolean shown;
        Runnable applied;

        @Override public void run() {
            synchronized (CursorMoves.this) {
                if (pending == this) pending = null;
            }
            target.place(x, y, shown);
            if (applied != null) applied.run();
        }
    }

    synchronized void barrier() { pending = null; }

    Runnable update(float x, float y, boolean shown) {
        return update(x, y, shown, null);
    }

    synchronized Runnable update(float x, float y, boolean shown, Runnable applied) {
        boolean post = pending == null || shown != pending.shown;
        if (post) pending = new Move();
        pending.x = x;
        pending.y = y;
        pending.shown = shown;
        pending.applied = applied; // A coalesced-away sample never reached the UI.
        return post ? pending : null;
    }
}
