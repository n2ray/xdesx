package com.termux.x11;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.io.OutputStream;

/**
 * 手机麦克风，给内置 Linux 的 PipeWire 源 "xdesk-mic"。谁在录，xdesk-audiod 是知道的（它自己的源节点有没有被调度），
 * 所以要麦克风的时候它直接在这里说一声；这个类连上 /tmp/xdesk-mic.sock 就是"在用"，断开就是"不用"——没有旗标文件，
 * 也没有 pactl subscribe。socket 的发送缓冲只有 20 ms，guest 不读就把录音线程挡住，而不是丢掉一段（0.3.x 的
 * 40 ms 空洞就是这样来的）。
 *
 * 未处理的麦克风（MIC，不是 VOICE_COMMUNICATION）：回声消除、降噪、增益由 Linux 里的程序自己做，像在 PC 上一样。
 */
final class LinuxMic implements AutoCloseable {
    private static final String TAG = "xdesx";
    private static final int RATE = 48000, CHUNK = RATE / 100 * 2;  // 10 ms of 16-bit mono
    private static final String SOCK = "xdesk-mic.sock";
    private final Context context;
    private final File sock;
    private final Runnable ask;
    private volatile Thread thread;
    private boolean asked, closed;
    /** 设备要麦克风（一个程序正在从 xdesk-mic 录音）。 */
    private boolean wanted;

    /** ask: request the permission (XdesxActivity), then call update(). Once per session. */
    LinuxMic(Context context, File tmp, Runnable ask) {
        this.context = context;
        this.ask = ask;
        sock = new File(tmp, SOCK);
    }

    /** xdesk-audiod says a program started or stopped recording from xdesk-mic. */
    synchronized void setWanted(boolean on) {
        if (closed || on == wanted) return;
        wanted = on;
        Log.i(TAG, "microphone " + (on ? "wanted" : "released"));
        if (!on) {
            thread = null;   // capture() sees it within 10 ms
            return;
        }
        start();
    }

    /** The permission was answered: start what is wanted now. */
    synchronized void update() {
        if (wanted && thread == null) start();
    }

    private void start() {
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
        wanted = false;
        thread = null;
    }

    private void capture() {
        Thread self = Thread.currentThread();
        LocalSocket s = null;
        AudioRecord rec = null;
        try {
            // Access may have changed between scheduling the worker and opening the recorder.
            if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) return;
            int min = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
            rec = new AudioRecord.Builder()
                    .setAudioSource(MediaRecorder.AudioSource.MIC)
                    .setAudioFormat(new AudioFormat.Builder()
                            .setSampleRate(RATE)
                            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .build())
                    .setBufferSizeInBytes(Math.max(min, 4 * CHUNK))
                    .build();
            rec.startRecording();
            /* 先开录音，再连 socket：这个连接就是设备的"手机的麦克风在录"的确认（没连上它会再问一次），所以它只在
             * AudioRecord 真的跑起来之后才出现——录音失败时设备看到的是"没人连"，而不是一段静音。 */
            s = new LocalSocket();
            s.connect(new LocalSocketAddress(sock.getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
            OutputStream out = s.getOutputStream();
            Log.i(TAG, "microphone on");
            byte[] buf = new byte[CHUNK];
            while (thread == self) {
                int n = rec.read(buf, 0, buf.length);
                if (n < 0) throw new IOException("AudioRecord.read " + n);
                out.write(buf, 0, n);           // blocks when the guest is behind: the rate, not a drop
            }
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "microphone", e);
        } finally {
            if (rec != null) rec.release();
            if (s != null) try { s.close(); } catch (IOException ignored) { }
            Log.i(TAG, "microphone off");
        }
        if (thread != self) return;
        synchronized (this) {
            if (thread != self) return;
            thread = null;
        }
        /* Failed while still wanted (the daemon not up yet, the microphone busy): again in a second */
        if (!closed && wanted) {
            try {
                Thread.sleep(1000);
            } catch (InterruptedException ignored) { }
            synchronized (this) {
                if (!closed && wanted && thread == null) start();
            }
        }
    }
}
