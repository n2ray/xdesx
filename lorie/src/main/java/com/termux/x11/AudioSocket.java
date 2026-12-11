package com.termux.x11;

import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.ParcelFileDescriptor;

import java.io.IOException;

/**
 * The desktop's sound as PCM, from the socket PulseAudio's simple-protocol module listens on in Termux's private
 * directory (xdesx, xdesx/xdesx) - a place the app itself cannot reach, which is why the X server opens it.
 */
public final class AudioSocket {
    private AudioSocket() { }

    public static ParcelFileDescriptor open(String path) throws IOException {
        try (LocalSocket s = new LocalSocket()) {
            s.connect(new LocalSocketAddress(path, LocalSocketAddress.Namespace.FILESYSTEM));
            return ParcelFileDescriptor.dup(s.getFileDescriptor());
        }
    }
}
