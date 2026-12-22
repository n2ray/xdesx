package com.termux.x11;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.IBinder;
import android.os.Looper;
import android.os.ParcelFileDescriptor;

import java.io.DataInputStream;

/** Disposable, otherwise idle emulator only. No display writes or microphone input. */
public final class ShellMediaCheck {
    public static void main(String[] args) throws Exception {
        Looper.prepare();
        Class.forName("android.app.ActivityThread").getMethod("systemMain").invoke(null);
        checkService("window", "android.view.IWindowManager");
        checkService("activity_task", "android.app.IActivityTaskManager");
        checkService("clipboard", "android.content.IClipboard");
        System.out.println("PASS window, task and clipboard service lookup");
        IBinder binder = ShellServices.get("SurfaceFlingerAIDL");
        if (!IPhysicalDisplays.DESCRIPTOR.equals(binder.getInterfaceDescriptor())) throw new AssertionError();
        long[] ids = IPhysicalDisplays.Stub.asInterface(binder).getPhysicalDisplayIds();
        if (ids.length == 0) throw new AssertionError("no physical display");
        for (long id : ids) {
            IBinder token = PanelFit.physicalToken(id);
            if (token == null || !token.equals(PanelFit.physicalToken(id))) throw new AssertionError("token");
        }
        if (PanelFit.physicalToken(-1L) != null) throw new AssertionError("unknown display");
        System.out.println("PASS physical token, repeat and missing display");
        OutputCapture capture = new OutputCapture();
        for (int i = 0; i < 2; i++) {
            try (DataInputStream pcm = new DataInputStream(
                    new ParcelFileDescriptor.AutoCloseInputStream(capture.start()))) {
                checkTone(pcm);
            } finally {
                capture.stop();
            }
            Thread.sleep(150);
        }
        System.exit(0);
    }

    private static void checkService(String name, String descriptor) throws Exception {
        IBinder service = ShellServices.get(name);
        if (service == null || !descriptor.equals(service.getInterfaceDescriptor())) throw new AssertionError(name);
    }

    private static void checkTone(DataInputStream pcm) throws Exception {
        int rate = OutputCapture.RATE;
        short[] tone = new short[rate];
        for (int i = 0; i < tone.length; i++) tone[i] = (short) (12000 * Math.sin(2 * Math.PI * 1000 * i / rate));
        AudioTrack track = new AudioTrack.Builder().setContext(AppDisplay.shellContext())
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build())
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(rate).setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                .setTransferMode(AudioTrack.MODE_STATIC).setBufferSizeInBytes(tone.length * 2).build();
        try {
            if (track.write(tone, 0, tone.length) != tone.length) throw new AssertionError("short write");
            track.play();
            byte[] buf = new byte[OutputCapture.CHUNK / 2];
            int good = 0;
            for (int i = 0; i < 200; i++) {
                pcm.readFully(buf);
                int crossings = 0;
                for (int j = 4; j < buf.length; j += 4) {
                    if (buf[j - 3] < 0 && buf[j + 1] >= 0) crossings++;
                }
                if (crossings >= 4 && crossings <= 6) good++;
            }
            if (good < 80) throw new AssertionError("no sustained tone: " + good);
            System.out.println("PASS 1 kHz output in " + good + " of 200 stereo PCM blocks");
        } finally {
            track.release();
        }
    }
}
