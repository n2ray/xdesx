// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.os.SystemClock;
import android.util.Log;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.ArrayDeque;

/** File worker only. Keep the receiver's video bitstream and encode its pre-Opus stereo mix for MP4. */
final class CastRecording {
    private final CaptureQueue<MediaFormat> queue;
    private final CaptureFiles.Movie movie;
    private final ArrayDeque<CaptureQueue.Frame> pending = new ArrayDeque<>();
    private final MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    private MediaCodec aac;
    private boolean started;
    private long lastAudio = -1, endUs;
    private int pendingBytes;

    CastRecording(CaptureQueue<MediaFormat> queue, CaptureFiles.Movie movie) {
        this.queue = queue;
        this.movie = movie;
    }

    /** True when only a playable prefix could be saved. */
    boolean write() throws InterruptedException, IOException {
        CaptureQueue.Frame frame = queue.take(5000);
        if (frame == null) throw new IOException("No wireless key frame");
        try {
            if (queue.hasSound()) {
                MediaFormat audio = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, CaptureQueue.RATE, 2);
                audio.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
                audio.setInteger(MediaFormat.KEY_BIT_RATE, 160000);
                aac = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
                aac.configure(audio, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
                aac.start();
            } else begin(null);
            do {
                if (frame.audio) {
                    encode(frame);
                } else if (started) {
                    movie.write(frame);
                } else {
                    // MediaMuxer needs both formats before start. Never add an empty audio track.
                    pending.addLast(frame);
                    pendingBytes += frame.data.remaining();
                    if (frame.timeUs > 1_000_000 || pendingBytes > 8 * 1024 * 1024)
                        throw new IOException("No audio from receiver route");
                }
                if (started && movie.lowSpace()) return true;
            } while ((frame = queue.take(5000)) != null);
            if (aac != null) encode(null);
            if (!started) throw new IOException("No audio samples");
            return queue.soundLost();
        } catch (MediaCodec.CodecException | IOException failure) {
            if (!started) throw failure;
            Log.w("XdesxCapture", "Audio encoder stopped", failure);
            return true;
        } finally {
            if (aac != null) aac.release();
        }
    }

    private void begin(MediaFormat audio) {
        movie.begin(queue.format(), audio);
        started = true;
        while (!pending.isEmpty()) movie.write(pending.removeFirst());
    }

    private void encode(CaptureQueue.Frame frame) throws IOException {
        long deadline = SystemClock.elapsedRealtime() + 1500;
        boolean submitted = false;
        while (SystemClock.elapsedRealtime() < deadline) {
            if (!submitted) {
                int index = aac.dequeueInputBuffer(5000);
                if (index >= 0) {
                    if (frame == null) {
                        aac.queueInputBuffer(index, 0, 0, endUs, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                    } else {
                        int n = frame.data.remaining();
                        ByteBuffer input = aac.getInputBuffer(index);
                        if (input == null || input.remaining() < n) throw new IOException("Short AAC input buffer");
                        input.put(frame.data);
                        aac.queueInputBuffer(index, 0, n, frame.timeUs, 0);
                        endUs = frame.timeUs + n * 1_000_000L / CaptureQueue.PCM_BYTES_PER_SEC;
                    }
                    submitted = true;
                }
            }
            int out = aac.dequeueOutputBuffer(info, frame == null ? 5000 : 0);
            if (out == MediaCodec.INFO_TRY_AGAIN_LATER && submitted && frame != null) return;
            if (out < 0) continue;
            try {
                if (info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                    if (!started) begin(aac.getOutputFormat());
                    info.presentationTimeUs = lastAudio = Math.max(lastAudio + 1, info.presentationTimeUs);
                    movie.audio(aac.getOutputBuffer(out), info);
                }
                if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) return;
            } finally { aac.releaseOutputBuffer(out, false); }
        }
        throw new IOException("AAC encoder timeout");
    }
}
