// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.os.Handler;
import android.os.SystemClock;
import android.view.PixelCopy;
import android.view.Surface;
import android.view.SurfaceHolder;
import java.io.IOException;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;

/** For a dedicated, single-layer desktop surface only. Never copy a Window or a phone display. */
final class SurfaceCapture {
    private static final int FPS = 30;
    private final Surface surface;
    private final BooleanSupplier suitable;
    private final Handler ui;
    private final int width, height;

    SurfaceCapture(SurfaceHolder holder, Handler ui) {
        this.ui = ui;
        surface = holder.getSurface();
        suitable = SurfaceProbe.captureGuard(surface);
        Rect size = holder.getSurfaceFrame();
        width = size.width();
        height = size.height();
    }

    private void copy(Bitmap target) throws IOException, InterruptedException {
        if (!suitable.getAsBoolean()) throw new IOException("Desktop compositor changed");
        CountDownLatch copied = new CountDownLatch(1);
        int[] result = {PixelCopy.ERROR_UNKNOWN};
        PixelCopy.request(surface, target, status -> {
            result[0] = status;
            copied.countDown();
        }, ui);
        if (!copied.await(2, TimeUnit.SECONDS) || result[0] != PixelCopy.SUCCESS || !suitable.getAsBoolean())
            throw new IOException("Desktop surface unavailable: " + result[0]);
    }

    Bitmap still() throws IOException, InterruptedException {
        if ((long) width * height > 4096L * 2160) throw new IOException("Desktop too large");
        Bitmap image = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        copy(image);
        return image;
    }

    /** At most one readback in flight. Falling behind lowers the local frame rate only. */
    boolean record(CaptureFiles.Movie movie, BooleanSupplier stopped) throws IOException, InterruptedException {
        double scale = Math.min(1, 1280.0 / Math.max(width, height));
        int w = Math.max(2, (int) (width * scale) & ~1), h = Math.max(2, (int) (height * scale) & ~1);
        MediaFormat format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
        format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
        format.setInteger(MediaFormat.KEY_BIT_RATE, 6_000_000);
        format.setInteger(MediaFormat.KEY_FRAME_RATE, FPS);
        format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
        format.setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0);
        MediaCodec codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
        Surface input = null;
        try {
            codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            input = codec.createInputSurface();
            codec.start();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            Bitmap bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            boolean full = false, finish = false;
            long deadline = 0, first = -1;
            while (true) {
                long next = SystemClock.uptimeMillis() + 1000 / FPS;
                if (!finish && !stopped.getAsBoolean() && !full) {
                    try { copy(bitmap); }
                    catch (IOException | IllegalArgumentException lost) {
                        if (first < 0) throw lost;
                        full = true; // drain the prefix if the source surface disappeared during a copy
                    }
                    if (!full && !stopped.getAsBoolean()) {
                        Canvas canvas = input.lockHardwareCanvas();
                        try { canvas.drawBitmap(bitmap, 0, 0, null); }
                        finally { input.unlockCanvasAndPost(canvas); }
                    }
                }
                if (!finish && (full || stopped.getAsBoolean())) {
                    codec.signalEndOfInputStream();
                    finish = true;
                    deadline = SystemClock.uptimeMillis() + 2000;
                }
                while (true) {
                    int index = codec.dequeueOutputBuffer(info, finish ? 20_000 : 0);
                    if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) movie.begin(codec.getOutputFormat());
                    else if (index < 0) break;
                    else {
                        try {
                            if (info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                                if (first < 0) first = info.presentationTimeUs;
                                info.presentationTimeUs -= first;
                                movie.write(codec.getOutputBuffer(index), info);
                                full |= movie.lowSpace();
                            }
                            if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) return full;
                        } finally { codec.releaseOutputBuffer(index, false); }
                    }
                }
                if (finish && SystemClock.uptimeMillis() >= deadline) return full;
                if (!finish) SystemClock.sleep(Math.max(0, next - SystemClock.uptimeMillis()));
            }
        } finally {
            if (input != null) input.release();
            codec.release();
        }
    }
}
