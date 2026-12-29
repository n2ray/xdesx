// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTimestamp;
import android.media.AudioTrack;
import android.os.Build;
import com.termux.x11.AudioRoute;
import java.nio.ByteBuffer;

/** Fallback with the same routing policy as the desktop. */
final class MacTrackOutput implements MacPcmPlayer.Output {
    private final AudioTrack track;
    private final AudioRoute.Playback playback;
    private final AudioTimestamp hardware=new AudioTimestamp();

    MacTrackOutput(AudioRoute route) {
        int mask=AudioFormat.CHANNEL_OUT_STEREO, pcm=AudioFormat.ENCODING_PCM_16BIT;
        int min=AudioTrack.getMinBufferSize(AudioPlayout.RATE,mask,pcm);
        track=new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build())
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(AudioPlayout.RATE)
                        .setChannelMask(mask).setEncoding(pcm).build())
                .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                .setBufferSizeInBytes(Math.max(min,AudioPlayout.TRACK_FRAMES*4)).build();
        try {
            playback=route.playback(track);
            try {
                track.setBufferSizeInFrames(3*AudioPlayout.FRAME);
                if (Build.VERSION.SDK_INT>=31) track.setStartThresholdInFrames(AudioPlayout.FRAME);
            } catch (IllegalArgumentException | IllegalStateException | UnsupportedOperationException ignored) {}
        } catch (RuntimeException e) {
            track.release();
            throw e;
        }
    }

    public int write(ByteBuffer data) {
        int bytes=track.write(data,data.remaining(),AudioTrack.WRITE_NON_BLOCKING);
        if (bytes<0 || bytes%4!=0) throw new IllegalStateException("AudioTrack write "+bytes);
        return bytes/4;
    }
    public void start() { track.play(); }
    public int burst() { return 0; }
    public int capacity() { return track.getBufferSizeInFrames(); }
    public int underruns() { return track.getUnderrunCount(); }
    public void checkRoute() { playback.check(track,track.getRoutedDevice()); }
    public boolean timestamp(long[] stamp) {
        if (!track.getTimestamp(hardware)) return false;
        stamp[0]=hardware.framePosition;
        stamp[1]=hardware.nanoTime;
        return true;
    }
    public void close() { track.release(); }
}
