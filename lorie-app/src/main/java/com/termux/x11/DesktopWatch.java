package com.termux.x11;

/** One blocking wait for session.sh or its X server to exit. No timer or extra thread. */
final class DesktopWatch {
    interface Server {
        /** Subscribe to process death. Return the unsubscribe action, or null if unavailable. */
        Runnable link(Runnable wake);
    }

    private Thread waiter = Thread.currentThread();

    private synchronized void wake() {
        if (waiter != null) waiter.interrupt();
    }

    /** True means rescan the pair. A notification alone never decides which process ended. */
    static boolean await(Process shell, Server server) {
        if (!shell.isAlive()) return false;
        DesktopWatch watch = new DesktopWatch();
        Runnable unlink = server.link(watch::wake);
        if (unlink == null) return false;
        try {
            shell.waitFor();
        } catch (InterruptedException wake) {
            // X exited or the owner closed this session.
        } finally {
            // A death callback may already be in flight when we unlink. It must not
            // interrupt the next discovery sleep or affect another session.
            synchronized (watch) { watch.waiter = null; }
            unlink.run();
            Thread.interrupted();
        }
        return true;
    }
}
