// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.graphics.Bitmap;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.media.MediaMetadataRetriever;
import android.media.MediaMuxer;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.system.ErrnoException;
import android.system.Os;
import android.system.StructStatVfs;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/** An item is visible to the gallery only after PNG encoding or the MP4 trailer succeeds. */
final class CaptureFiles implements AutoCloseable {
    private final ContentResolver resolver;
    private final Uri uri;
    private boolean published;

    CaptureFiles(Context context, boolean video) throws IOException {
        resolver = context.getContentResolver();
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.ROOT).format(new Date());
        String dir = video ? Environment.DIRECTORY_MOVIES : Environment.DIRECTORY_PICTURES;
        ContentValues metadata = new ContentValues();
        metadata.put(MediaStore.MediaColumns.DISPLAY_NAME, "xdesx-" + stamp + (video ? ".mp4" : ".png"));
        metadata.put(MediaStore.MediaColumns.MIME_TYPE, video ? "video/mp4" : "image/png");
        metadata.put(MediaStore.MediaColumns.RELATIVE_PATH, dir + "/xdesx");
        metadata.put(MediaStore.MediaColumns.IS_PENDING, 1);
        uri = resolver.insert(video ? MediaStore.Video.Media.EXTERNAL_CONTENT_URI
                : MediaStore.Images.Media.EXTERNAL_CONTENT_URI, metadata);
        if (uri == null) throw new IOException("MediaStore insert");
    }

    Uri publish() throws IOException {
        ContentValues metadata = new ContentValues();
        metadata.put(MediaStore.MediaColumns.IS_PENDING, 0);
        if (resolver.update(uri, metadata, null, null) != 1) throw new IOException("MediaStore update");
        published = true;
        return uri;
    }

    @Override public void close() {
        if (!published) try { resolver.delete(uri, null, null); }
        catch (RuntimeException e) { Log.w("XdesxCapture", "Removing pending media", e); }
    }

    void png(Bitmap bitmap) throws IOException {
        try (OutputStream out = resolver.openOutputStream(uri)) {
            if (out == null || !bitmap.compress(Bitmap.CompressFormat.PNG, 100, out))
                throw new IOException("PNG write");
        }
    }

    Movie movie() throws IOException {
        ParcelFileDescriptor fd = resolver.openFileDescriptor(uri, "rw");
        if (fd == null) throw new IOException("Movie open");
        try {
            return new Movie(new MediaMuxer(fd.getFileDescriptor(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4), fd);
        } catch (IOException | RuntimeException e) {
            fd.close();
            throw e;
        }
    }

    /** Decode one self-contained sync sample with platform color conversion, away from the casting thread. */
    static Bitmap still(Context context, MediaFormat format, CaptureQueue.Frame frame) throws IOException {
        File temp = File.createTempFile("xdesx-still-", ".mp4", context.getCacheDir());
        try (RandomAccessFile file = new RandomAccessFile(temp, "rw")) {
            if (!temp.delete()) throw new IOException("Could not unlink temporary frame");
            try (Movie movie = new Movie(new MediaMuxer(file.getFD(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4), null)) {
                movie.begin(format);
                movie.write(frame);
            }
            try (MediaMetadataRetriever reader = new MediaMetadataRetriever()) {
                reader.setDataSource(file.getFD());
                Bitmap bitmap = reader.getFrameAtTime(0, MediaMetadataRetriever.OPTION_CLOSEST_SYNC);
                if (bitmap == null) throw new IOException("No decoded frame");
                return bitmap;
            }
        }
    }

    static final class Movie implements AutoCloseable {
        private final MediaMuxer muxer;
        private final ParcelFileDescriptor file;
        private final MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        private int track = -1, audioTrack = -1, samples;
        private long bytes, checkAt;

        Movie(MediaMuxer muxer, ParcelFileDescriptor file) {
            this.muxer = muxer;
            this.file = file;
        }

        void begin(MediaFormat format) { begin(format, null); }

        void begin(MediaFormat format, MediaFormat audio) {
            track = muxer.addTrack(format);
            if (audio != null) audioTrack = muxer.addTrack(audio);
            muxer.start();
        }

        void audio(ByteBuffer data, MediaCodec.BufferInfo sample) {
            muxer.writeSampleData(audioTrack, data, sample);
            bytes += sample.size;
        }

        void write(CaptureQueue.Frame frame) {
            info.set(0, frame.data.remaining(), frame.timeUs, frame.key ? MediaCodec.BUFFER_FLAG_KEY_FRAME : 0);
            write(frame.data, info);
        }

        void write(ByteBuffer data, MediaCodec.BufferInfo sample) {
            muxer.writeSampleData(track, data, sample);
            bytes += sample.size;
            samples++;
        }

        // Keep room for the trailer and stop before storage exhaustion, even on a long session.
        boolean lowSpace() {
            if (bytes < checkAt) return false;
            checkAt = bytes + 8 * 1024 * 1024;
            try {
                StructStatVfs disk = Os.fstatvfs(file.getFileDescriptor());
                return disk.f_bavail * disk.f_frsize < 64L * 1024 * 1024;
            } catch (ErrnoException unavailable) {
                Log.w("XdesxCapture", "Cannot check recording volume", unavailable);
                return true;
            }
        }

        @Override public void close() throws IOException {
            try {
                if (samples == 0) throw new IOException("No video frames");
                if (samples == 1) {
                    info.set(0, 0, 33_333, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                    muxer.writeSampleData(track, ByteBuffer.allocate(1), info);
                }
                muxer.stop();
            } finally {
                try { muxer.release(); }
                finally { if (file != null) file.close(); }
            }
        }
    }
}
