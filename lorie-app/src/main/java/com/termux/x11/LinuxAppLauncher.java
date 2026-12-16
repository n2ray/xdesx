package com.termux.x11;

import android.os.FileObserver;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;

import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.StandardOpenOption;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** Direct client of the session's xdesk-launch --serve. Its /tmp is the app's linux-tmp. */
final class LinuxAppLauncher {
    private final File dir;
    private final File pipe;

    LinuxAppLauncher(File tmp) {
        dir = new File(tmp, "xdesk-launch");
        pipe = new File(dir, "req");
    }

    void prepare() throws IOException {
        // The observer needs the directory before the guest starts, even on the first cold launch.
        if (!dir.mkdir() && !Files.isDirectory(dir.toPath(), LinkOption.NOFOLLOW_LINKS))
            throw new IOException("Cannot create the Ubuntu launcher directory");
        Files.deleteIfExists(pipe.toPath());
    }

    // One observer at a time on this directory. The session serializes size checks and spawns too.
    synchronized String launch(List<String> fields) throws IOException, InterruptedException {
        String id = UUID.randomUUID().toString();
        File request = new File(dir, id + ".req");
        File reply = new File(dir, id + ".pid");
        CountDownLatch ready = new CountDownLatch(1);
        CountDownLatch answered = new CountDownLatch(1);
        FileObserver events = new FileObserver(dir, FileObserver.MOVED_TO) {
            @Override public void onEvent(int event, String name) {
                if (pipe.getName().equals(name)) ready.countDown();
                if (reply.getName().equals(name)) answered.countDown();
            }
        };
        events.startWatching();
        try {
            // Both the listening FIFO and complete replies are published by rename. Watch first,
            // then check existence so a warm server or an immediate response cannot be missed.
            await(pipe, ready, 10, "The built-in Linux's desktop is not running");
            try {
                Files.write(request.toPath(), (String.join("\n", fields) + "\n").getBytes(StandardCharsets.UTF_8),
                        StandardOpenOption.CREATE_NEW);
                // A failed/late reply may already have launched the app. Never retry a posted request.
                post(id);
                await(reply, answered, fields.get(6).isEmpty() ? 5 : 20,
                        "The built-in Linux's desktop did not start the program");
                return result(reply);
            } finally {
                request.delete();
                reply.delete();
            }
        } catch (ErrnoException e) {
            throw new IOException("The built-in Linux's desktop did not answer", e);
        } finally {
            events.stopWatching();
        }
    }

    private static void await(File file, CountDownLatch event, int seconds, String error)
            throws InterruptedException, IOException {
        if (!file.exists() && !event.await(seconds, TimeUnit.SECONDS) && !file.exists())
            throw new IOException(error);
    }

    private void post(String id) throws ErrnoException, IOException {
        // A dead session can leave a FIFO without a reader. One short write is atomic (below PIPE_BUF).
        FileDescriptor fd = Os.open(pipe.getPath(), OsConstants.O_WRONLY | OsConstants.O_NONBLOCK
                | OsConstants.O_NOFOLLOW, 0);
        try {
            byte[] line = (id + "\n").getBytes(StandardCharsets.US_ASCII);
            if (!OsConstants.S_ISFIFO(Os.fstat(fd).st_mode) || Os.write(fd, line, 0, line.length) != line.length)
                throw new IOException("Invalid Ubuntu launcher pipe");
        } finally {
            Os.close(fd);
        }
    }

    private static String result(File reply) throws ErrnoException, IOException {
        FileDescriptor fd = Os.open(reply.getPath(), OsConstants.O_RDONLY | OsConstants.O_NONBLOCK
                | OsConstants.O_NOFOLLOW, 0);
        try {
            if (!OsConstants.S_ISREG(Os.fstat(fd).st_mode)) throw new IOException("Invalid Ubuntu launcher reply");
            byte[] buf = new byte[4096];
            int n = Os.read(fd, buf, 0, buf.length);
            String line = new String(buf, 0, n, StandardCharsets.UTF_8).split("\n", 2)[0].trim();
            if (line.startsWith("!") || line.matches("[1-9][0-9]*")) return line;
            throw new IOException("Invalid Ubuntu launcher reply");
        } finally {
            Os.close(fd);
        }
    }
}
