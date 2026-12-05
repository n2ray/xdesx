package com.termux.x11;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.os.FileObserver;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;

import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;

/**
 * The phone's microphone for the Ubuntu session's programs. PipeWire's source "xdesk-mic" reads the FIFO
 * /tmp/xdesk-mic (mono, 48 kHz, s16le; xdesk-session); this writes into it, and only while a program records from
 * that source: xdesk-session keeps /tmp/xdesk-mic-on then, watched here. The plain microphone, unprocessed, as a PC
 * gives it. Whatever is not written (no permission, the app gone) is silence there.
 */
final class LinuxMic implements AutoCloseable {
    private static final String TAG = "XDesk";
    private static final int RATE = 48000, CHUNK = RATE / 100 * 2;  // 10 ms of 16-bit mono
    private static final String FLAG = "xdesk-mic-on";
    private final Context context;
    private final File fifo, flag;
    private final Runnable ask;
    private final FileObserver observer;
    private volatile Thread thread;
    private boolean asked, closed;

    /** ask: request the permission (XdesxActivity), then call update(). Once per session. */
    LinuxMic(Context context, File tmp, Runnable ask) {
        this.context = context;
        this.ask = ask;
        fifo = new File(tmp, "xdesk-mic");
        flag = new File(tmp, FLAG);
        observer = new FileObserver(tmp, FileObserver.CREATE | FileObserver.DELETE
                | FileObserver.MOVED_TO | FileObserver.MOVED_FROM) {
            @Override public void onEvent(int event, String path) {
                if (FLAG.equals(path)) update();
            }
        };
        observer.startWatching();
        update();
    }

    synchronized void update() {
        boolean want = !closed && flag.exists();
        if (want == (thread != null)) return;
        if (!want) {
            thread = null;  // capture() sees it within 10 ms
            return;
        }
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            if (!asked) {
                asked = true;
                ask.run();
            }
            return;
        }
        Thread t = new Thread(this::capture, "xdesk-mic");
        thread = t;
        t.start();
    }

    @Override public synchronized void close() {
        closed = true;
        observer.stopWatching();
        thread = null;
    }

    @android.annotation.SuppressLint("MissingPermission")  // checked in update()
    private void capture() {
        Thread self = Thread.currentThread();
        FileDescriptor out = null;
        AudioRecord rec = null;
        try {
            // Non-blocking: without PipeWire holding it this fails (ENXIO) instead of waiting, and a PipeWire that
            // does not read drops 10 ms at a time instead of stopping the microphone
            out = Os.open(fifo.getPath(), OsConstants.O_WRONLY | OsConstants.O_NONBLOCK, 0);
            int min = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
            rec = new AudioRecord.Builder()
                    // The plain microphone: Linux programs do their own echo cancelling, noise suppression and gain (WebRTC
                    // in Chrome/Firefox, PipeWire filters), as on a PC. VOICE_COMMUNICATION's processing on top gave
                    // -45 dB speech with 200-260 ms of digital silence cut into it (measured, HyperOS)
                    .setAudioSource(MediaRecorder.AudioSource.MIC)
                    .setAudioFormat(new AudioFormat.Builder()
                            .setSampleRate(RATE)
                            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .build())
                    .setBufferSizeInBytes(Math.max(min, 4 * CHUNK))
                    .build();
            rec.startRecording();
            Log.i(TAG, "microphone on");
            byte[] buf = new byte[CHUNK];
            while (thread == self) {
                int n = rec.read(buf, 0, buf.length);
                if (n < 0) throw new IOException("AudioRecord.read " + n);
                try {
                    Os.write(out, buf, 0, n);
                } catch (ErrnoException e) {
                    if (e.errno != OsConstants.EAGAIN) throw e;
                }
            }
        } catch (ErrnoException | IOException | RuntimeException e) {
            Log.w(TAG, "microphone", e);
        } finally {
            if (rec != null) rec.release();
            if (out != null) try { Os.close(out); } catch (ErrnoException ignored) { }
            Log.i(TAG, "microphone off");
        }
        if (thread != self) return;
        // Failed while still wanted (PipeWire not there yet, the microphone busy): again in a second, as the flag stays
        // and no event would come. After a session that died with it, the retries only open the FIFO (ENXIO, the
        // microphone stays off) until close() or the next start, which removes the flag
        try {
            Thread.sleep(1000);
        } catch (InterruptedException ignored) { }
        synchronized (this) {
            if (thread != self) return;
            thread = null;
        }
        update();
    }
}
