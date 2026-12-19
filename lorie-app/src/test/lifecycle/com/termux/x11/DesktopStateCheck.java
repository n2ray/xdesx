package com.termux.x11;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CyclicBarrier;

/**
 * The desktop's start and stop, on a JVM (lorie-app/src/test/lifecycle/run.sh): what {@link DesktopState} decides about
 * the calls the app makes. The one that matters is beta.50's - onCreate starts the desktop and the reopen that reaches
 * onNewIntent starts it again while the first is still unpacking, and both ran: two {@code session.sh}, two X servers on
 * :19, xfwm4 under one and the panel under the other. On a phone that is a black screen and a second start is not
 * possible to wait for; here it is a call.
 */
public final class DesktopStateCheck {
    private static int checks;

    public static void main(String[] args) throws Exception {
        oneStartWhileAnotherStarts();
        aReopenOfTheDesktopIsNoStart();
        aCloseBeforeTheSpawn();
        thePhoneSSessionOfBeta50();
        aStartAfterTheStop();
        catalogAndDisplayAreIndependent();
        System.out.println("DesktopStateCheck: " + checks + " checks ok");
    }

    private static void catalogAndDisplayAreIndependent() {
        DesktopState s = new DesktopState();
        int old = s.start();
        s.up(old);
        check("X can serve the panel while scanning", s.running() && s.catalogPending());
        s.end();
        check("closing discards an unfinished catalog", !s.catalogPending());
        int current = s.start();
        s.catalogFinished(old);
        check("an old scan cannot finish the replacement", s.catalogPending());
        s.catalogFinished(current);
        check("the catalog can finish first", !s.catalogPending() && s.starting());
        s.up(current);
        check("a reopen keeps the published catalog", s.start() < 0 && !s.catalogPending());
        s.end();
        current = s.start();
        s.up(current);
        s.catalogFinished(current);
        check("a completed or failed scan releases waiters without ending X", s.running() && !s.catalogPending());
    }

    /** The race itself: 8 callers at once, 200 times - one of them is the start. */
    private static void oneStartWhileAnotherStarts() throws Exception {
        for (int round = 0; round < 200; round++) {
            DesktopState state = new DesktopState();
            int callers = 8;
            CyclicBarrier gate = new CyclicBarrier(callers);
            List<Integer> tokens = new ArrayList<>();   // synchronized below: the barrier already orders the start
            List<Thread> threads = new ArrayList<>();
            for (int i = 0; i < callers; i++) {
                Thread t = new Thread(() -> {
                    try { gate.await(); } catch (Exception e) { throw new IllegalStateException(e); }
                    int token = state.start();
                    synchronized (tokens) { tokens.add(token); }
                });
                t.start();
                threads.add(t);
            }
            for (Thread t : threads) t.join();
            int started = 0;
            for (int token : tokens) if (token >= 0) started++;
            check("one start of " + callers + " at the same moment (round " + round + ")", started == 1);
            check("the ones that did not start say so", tokens.contains(-1));
        }
        DesktopState state = new DesktopState();
        int token = state.start();
        check("the start is STARTING, not up", state.starting() && !state.running() && state.current(token));
        state.up(token);
        check("its shell and its X server are up: RUNNING, the same start", state.running() && state.current(token));
    }

    /** Opening the app again while the desktop runs is the normal re-open: no second desktop, and the desktop stays. */
    private static void aReopenOfTheDesktopIsNoStart() {
        DesktopState state = new DesktopState();
        int first = state.start();
        state.up(first);
        check("a reopen while the desktop runs is not a start", state.start() == -1);
        check("and the desktop that runs is the one that was started", state.running() && state.current(first));
        state.end();
        check("after its end nothing runs", !state.running() && !state.starting() && !state.current(first));
        int next = state.start();
        check("the next open starts it again", next >= 0 && next != first);
    }

    /**
     * beta.50's other half: a close that comes while the start is still unpacking. The start must not spawn afterwards -
     * and a start that comes after the close is a start (the state is not stuck in STARTING).
     */
    private static void aCloseBeforeTheSpawn() {
        DesktopState state = new DesktopState();
        int cancelled = state.start();
        state.end();
        check("a close before the spawn ends that start: what it would spawn finds itself over",
                !state.current(cancelled));
        state.up(cancelled);
        check("the cancelled start cannot make itself RUNNING afterwards", !state.running());
        int next = state.start();
        check("and the next open is a start again", next >= 0 && state.current(next));
        state.up(next);
        check("... which then comes up", state.running());
    }

    /** The two calls the phone made within a second: onCreate's and the reopen's, with no end between them. */
    private static void thePhoneSSessionOfBeta50() {
        DesktopState state = new DesktopState();
        int oncreate = state.start();
        int reopen = state.start();
        check("beta.50: the second start of the same second is not a start", oncreate >= 0 && reopen == -1);
        state.up(oncreate);
        check("one desktop came up, not two", state.running() && state.start() == -1);
    }

    /** The stop of the system's session is not the desktop's end; the desktop's own end is what allows a new start. */
    private static void aStartAfterTheStop() {
        DesktopState state = new DesktopState();
        check("no desktop, no token to refresh the launcher for", state.token() == -1);
        int desktop = state.start();
        state.up(desktop);
        check("a desktop that runs takes no start", state.start() == -1);
        check("the running desktop's token is its start's", state.token() == desktop);
        state.end();
        check("... and it is gone with the desktop", state.token() == -1);
        int again = state.start();
        check("a start after the end is a start, and the old one is over", again >= 0 && !state.current(desktop));
        state.up(desktop);
        check("the old start cannot claim the new desktop", !state.running());
    }

    private static void check(String what, boolean ok) {
        checks++;
        if (!ok) throw new AssertionError(what);
    }
}
