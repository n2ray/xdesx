package com.termux.x11;

/**
 * The desktop's start and its end, as one decision over one field: a desktop is one, so a start that arrives while
 * another is starting or running is not a start. beta.50 broke that: the app was opened twice within a second - the
 * activity's onCreate and the reopen that reached onNewIntent - and both starts ran, because "is a desktop there" was
 * asked on the thread that was still unpacking and scanning the app catalog. The screen then had two {@code session.sh}
 * and two X servers on :19, the window manager on one and the panel on the other, which is a black screen.
 *
 * <p>The token a start returns is what that start says with: {@link #up}, {@link #current}. A close ends the start that
 * is under way, so the thread running it must not spawn anything afterwards - and a close that comes first is never lost
 * to a start that comes second (which was the other half of beta.50: run() cleared the flag its close had set).
 *
 * <p>Only the state machine is here, so a JVM check can ask what the phone's own sequence of calls decides
 * (lorie-app/src/test/lifecycle, {@code DesktopStateCheck}).
 */
final class DesktopState {
    enum Phase { NONE, STARTING, RUNNING }

    private Phase phase = Phase.NONE;
    /** Counts every start and every end: a token that is not the current one belongs to a start that is over. */
    private int token;
    private boolean catalogPending;

    /** This start's token, or -1 when a desktop is starting or running: the desktop is one. */
    synchronized int start() {
        if (phase != Phase.NONE) return -1;
        phase = Phase.STARTING;
        catalogPending = true;
        return ++token;
    }

    /** The desktop of that start is up - its shell and the X server of that shell: RUNNING, still the same start. */
    synchronized void up(int t) {
        if (t == token && phase == Phase.STARTING) phase = Phase.RUNNING;
    }

    /** The end of a start, of the desktop it became, or a close before it spawned: the next start may take it. */
    synchronized void end() {
        token++;
        phase = Phase.NONE;
        catalogPending = false;
    }

    /** Package enumeration can finish before or after the X server, or fail independently. */
    synchronized void catalogFinished(int t) {
        if (t == token) catalogPending = false;
    }

    synchronized boolean catalogPending() { return catalogPending; }

    /** The start that is under way or running, or -1. */
    synchronized int token() { return phase == Phase.NONE ? -1 : token; }

    synchronized boolean current(int t) { return t == token && phase != Phase.NONE; }
    synchronized boolean starting() { return phase == Phase.STARTING; }
    synchronized boolean running() { return phase == Phase.RUNNING; }
}
