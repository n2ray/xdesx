package com.termux.x11;

import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.ParcelFileDescriptor;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;

import java.io.FileDescriptor;
import java.io.IOException;

/**
 * The desktop's sound as PCM, non-blocking: the FIFO PipeWire's sink "xdesk" writes (built-in Linux, xdesk-session),
 * or the socket of PulseAudio's simple protocol (Termux, or a built-in Linux without PipeWire).
 */
public final class AudioPipe {
    private AudioPipe() { }

    public static ParcelFileDescriptor open(String path) throws IOException {
        try {
            if (OsConstants.S_ISFIFO(Os.stat(path).st_mode)) {
                // Non-blocking, or opening waits for a writer: a FIFO no PipeWire holds would hang here
                FileDescriptor fd = Os.open(path, OsConstants.O_RDONLY | OsConstants.O_NONBLOCK | OsConstants.O_CLOEXEC, 0);
                try {
                    return ParcelFileDescriptor.dup(fd);
                } finally {
                    Os.close(fd);
                }
            }
            try (LocalSocket s = new LocalSocket()) {
                s.connect(new LocalSocketAddress(path, LocalSocketAddress.Namespace.FILESYSTEM));
                ParcelFileDescriptor pfd = ParcelFileDescriptor.dup(s.getFileDescriptor());
                Os.fcntlInt(pfd.getFileDescriptor(), OsConstants.F_SETFL, OsConstants.O_NONBLOCK);
                return pfd;
            }
        } catch (ErrnoException e) {
            throw e.rethrowAsIOException();
        }
    }
}
