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
import java.io.FileInputStream;
import java.io.IOException;

/**
 * The phone's microphone for the Ubuntu session's programs. PipeWire's source "xdesk-mic" reads the FIFO
 * /tmp/xdesk-mic (mono, 48 kHz, s16le; xdesk-session); this writes into it, and only while a program records from
 * that source: xdesk-session keeps /tmp/xdesk-mic-on then, watched here. VOICE_COMMUNICATION: Android's echo
 * cancellation and noise suppression apply. Whatever is not written (no permission, the app gone) is silence there.
 */
final class LinuxMic implements AutoCloseable {
    private static final String TAG = "XDesk";
    private static final int RATE = 48000, CHUNK = RATE / 100 * 2;  // 10 ms of 16-bit mono
    /**
     * PipeWire's source takes one quantum a cycle, never more: what its late cycles (no realtime priority) leave in the
     * FIFO stays, up to the FIFO's 64 KiB (0.7 s behind). Past MAX nothing is written until it is under KEEP again.
     */
    private static final int MAX_BACKLOG = 12 * CHUNK, KEEP_BACKLOG = 4 * CHUNK;
    /**
     * PipeWire's pipe source takes what the FIFO holds each cycle and nothing waits: an empty FIFO at a cycle is a gap
     * in the recording. AudioRecord hands 10-20 ms at a time and the guest's cycles are late now and then, so the FIFO
     * starts this far ahead (silence) and the backlog is kept between it and MAX instead of near zero.
     */
    private static final int CUSHION = 4 * CHUNK;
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
                    .setAudioSource(MediaRecorder.AudioSource.VOICE_COMMUNICATION)
                    .setAudioFormat(new AudioFormat.Builder()
                            .setSampleRate(RATE)
                            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .build())
                    .setBufferSizeInBytes(Math.max(min, 4 * CHUNK))
                    .build();
            // Quiet through Linux (-34 dB peaks on a WebRTC test): Android's gain control where the phone has one
            if (android.media.audiofx.AutomaticGainControl.isAvailable()) {
                android.media.audiofx.AutomaticGainControl agc =
                        android.media.audiofx.AutomaticGainControl.create(rec.getAudioSessionId());
                if (agc != null) agc.setEnabled(true);
            }
            rec.startRecording();
            Log.i(TAG, "microphone on");
            try {
                android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);
            } catch (RuntimeException e) {
                Log.w(TAG, "microphone priority: " + e);
            }
            // FIONREAD works on either end of a pipe: the backlog without a reader of our own (which would keep the
            // FIFO open after PipeWire is gone)
            FileInputStream queued = new FileInputStream(out);
            boolean skipping = false;
            byte[] buf = new byte[CHUNK];
            try {
                Os.write(out, new byte[CUSHION], 0, CUSHION);
            } catch (ErrnoException e) {
                if (e.errno != OsConstants.EAGAIN) throw e;
            }
            while (thread == self) {
                int n = rec.read(buf, 0, buf.length);
                if (n < 0) throw new IOException("AudioRecord.read " + n);
                int backlog = queued.available();
                if (skipping ? backlog > KEEP_BACKLOG : backlog > MAX_BACKLOG) {
                    if (!skipping) Log.i(TAG, "microphone: " + backlog * 1000 / (2 * RATE) + " ms queued, dropping");
                    skipping = true;
                    continue;
                }
                skipping = false;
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
