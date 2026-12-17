package com.termux.x11;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** Drive the same blocking wait with a controllable process and simulated Binder death. */
public final class DesktopWatchCheck {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    private static final class Shell extends Process {
        final CountDownLatch waiting = new CountDownLatch(1);
        final CountDownLatch exit = new CountDownLatch(1);
        int waits;
        public int waitFor() throws InterruptedException {
            waits++;
            waiting.countDown();
            exit.await();
            return 0;
        }
        public boolean isAlive() { return exit.getCount() != 0; }
        public void destroy() { exit.countDown(); }
        public int exitValue() { throw new UnsupportedOperationException(); }
        public java.io.InputStream getInputStream() { throw new UnsupportedOperationException(); }
        public java.io.InputStream getErrorStream() { throw new UnsupportedOperationException(); }
        public java.io.OutputStream getOutputStream() { throw new UnsupportedOperationException(); }
    }

    private static final class Server implements DesktopWatch.Server {
        Runnable wake;
        int unlinked;
        public Runnable link(Runnable callback) {
            wake = callback;
            return () -> { unlinked++; wake.run(); }; // Death delivery raced with unlink.
        }
    }

    private static void exercise(int event) throws InterruptedException {
        Shell shell = new Shell();
        Server server = new Server();
        boolean[] done = new boolean[1];
        Thread watch = new Thread(() -> {
            done[0] = DesktopWatch.await(shell, server) && !Thread.currentThread().isInterrupted();
        });
        watch.setDaemon(true);
        watch.start();
        check(shell.waiting.await(3, TimeUnit.SECONDS));
        if (event == 0) shell.destroy();
        if (event == 1) server.wake.run();
        if (event == 2) watch.interrupt();
        watch.join(3000);
        check(!watch.isAlive() && done[0] && server.unlinked == 1 && shell.waits == 1);
        check(shell.isAlive() == (event != 0));
    }

    public static void main(String[] args) throws InterruptedException {
        for (int event = 0; event < 3; event++) exercise(event);
        Shell shell = new Shell();
        check(!DesktopWatch.await(shell, wake -> null) && shell.waits == 0); // No Binder.
        check(DesktopWatch.await(shell, wake -> {
            wake.run(); // X died between subscription and waitFor().
            return () -> { };
        }));
        check(!Thread.currentThread().isInterrupted());
        shell.destroy();
        check(!DesktopWatch.await(shell, new Server()) && shell.waits == 1);
    }
}
