package io.github.n2ray.xdesk.receiver;

import android.media.MediaCodec;
import android.media.MediaFormat;
import android.util.Log;

import io.github.n2ray.xdesx.video.AudioLane;
import io.github.rasulnurmamedow.moonlighthost.Moonlight;
import io.github.n2ray.xdesx.video.VideoWire;

import java.io.IOException;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;

/** One direct audio run. Never wait for a codec on the control/packet reader. */
final class DirectAudio extends Thread {
    private static final byte[] CONFIG = {(byte)0xf8, (byte)0xe6, 0x51, 0x34, (byte)0xe0, 0};
    private static final class Unit {
        final byte[] data;
        final long pts;
        final boolean mapped;
        Unit(byte[] data, long pts, boolean mapped) {
            this.data = data;
            this.pts = pts;
            this.mapped = mapped;
        }
    }

    private final Audio audio;
    private final ArrayBlockingQueue<Unit> input = new ArrayBlockingQueue<>(24);
    private final ArrayDeque<Unit> pending = new ArrayDeque<>();
    private volatile boolean stopped;

    final boolean desktop;

    DirectAudio(Audio audio, boolean desktop) {
        super(desktop ? "Desktop Opus" : "Mac AAC");
        this.desktop = desktop;
        this.audio = audio;
        audio.attach(this);
        start();
    }

    private volatile AudioLane.Receiver lane;
    interface Reply { void send(byte[] data); }

    void listen(Socket socket, VideoWire keys, int epoch, long run, Reply reply) {
        try {
            AudioLane.Receiver next = new AudioLane.Receiver(socket, keys, epoch, run, new AudioLane.Sink() {
                @Override public boolean offer(byte[] au, long pts, boolean mapped) {
                    return DirectAudio.this.offer(au, pts, mapped);
                }
                @Override public void feedback(byte[] data) { reply.send(data); }
            });
            lane = next;
            if (stopped) next.close();
            else next.start();
        } catch (IOException | RuntimeException unavailable) {
            Log.i(MainActivity.TAG, "UDP audio unavailable, keeping TCP");
        }
    }

    boolean tcp(int number, byte[] au, long pts, boolean mapped) {
        if (stopped) return false;
        AudioLane.Receiver current = lane;
        return current == null ? offer(au, pts, mapped) : current.tcp(number, au, pts, mapped);
    }

    private boolean offer(byte[] data, long pts, boolean mapped) {
        if (stopped) return false;
        Unit next = new Unit(data, pts, mapped);
        if (input.offer(next)) return true;
        // Producers are serialized by AudioLane. A full decode queue is
        // transient pressure, not a dead UDP socket. Prefer fresh sound.
        Unit oldest = input.peek();
        if (oldest != null && input.remove(oldest)) audio.inputDrops.incrementAndGet();
        return !stopped && input.offer(next);
    }

    void close() {
        stopped = true;
        if (lane != null) lane.close();
        audio.attach(null);
        interrupt();
    }

    private void decodeOpus() throws InterruptedException, IOException {
        byte[] pcm = new byte[Moonlight.PCM_BYTES];
        try (Moonlight.AudioDecoder opus = new Moonlight.AudioDecoder()) {
            while (!stopped) {
                Unit unit = input.take();
                if (!opus.decodeFrame(unit.data, unit.data.length, pcm))
                    throw new IOException("invalid desktop Opus");
                audio.direct(this, pcm, unit.pts + 5000, unit.mapped);
            }
        }
    }

    @Override public void run() {
        try { android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_AUDIO); }
        catch (RuntimeException ignored) { }
        MediaCodec decoder = null;
        try {
            if (desktop) { decodeOpus(); return; }
            MediaFormat format = MediaFormat.createAudioFormat("audio/mp4a-latm", 48000, 2);
            format.setByteBuffer("csd-0", ByteBuffer.wrap(CONFIG));
            decoder = MediaCodec.createDecoderByType("audio/mp4a-latm");
            decoder.configure(format, null, null, 0);
            decoder.start();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            Unit next = null;
            byte[] pcm = new byte[480 * 4];
            long progress = System.nanoTime();
            while (!stopped) {
                if (next == null) next = input.poll(pending.isEmpty() ? 40 : 1, TimeUnit.MILLISECONDS);
                if (next != null) {
                    int i = decoder.dequeueInputBuffer(2000);
                    if (i >= 0) {
                        decoder.getInputBuffer(i).put(next.data);
                        decoder.queueInputBuffer(i, 0, next.data.length, next.pts, 0);
                        pending.addLast(next);
                        next = null;
                    }
                }
                while (!stopped) {
                    // Wait briefly for the current AU instead of deferring output to the next packet.
                    int i = decoder.dequeueOutputBuffer(info, pending.isEmpty() || !input.isEmpty() ? 0 : 1500);
                    if (i == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        MediaFormat f = decoder.getOutputFormat();
                        if (f.getInteger(MediaFormat.KEY_SAMPLE_RATE) != 48000
                                || f.getInteger(MediaFormat.KEY_CHANNEL_COUNT) != 2)
                            throw new IOException("unexpected Mac audio format");
                        continue;
                    }
                    if (i < 0) break;
                    try {
                        if (info.size == 0 || (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) continue;
                        // AAC-ELD has one 480-frame PCM block per AU, in decode order.
                        if (info.size != 480 * 4 || pending.isEmpty()) throw new IOException("unexpected Mac audio block");
                        Unit unit = pending.removeFirst();
                        decoder.getOutputBuffer(i).get(pcm);
                        audio.direct(this, pcm, unit.pts + 10000, unit.mapped);
                        progress = System.nanoTime();
                    } finally {
                        decoder.releaseOutputBuffer(i, false);
                    }
                }
                if (pending.isEmpty() && next == null) progress = System.nanoTime();
                if (pending.size() >= 20 || System.nanoTime() - progress > 250_000_000L)
                    throw new IOException("Mac AAC decoder stalled");
            }
        } catch (InterruptedException done) {
            interrupt();
        } catch (IOException | RuntimeException | LinkageError e) {
            if (!stopped) Log.w(MainActivity.TAG, getName() + " unavailable, requesting phone audio", e);
        } finally {
            stopped = true;
            if (lane != null) lane.close();
            if (decoder != null) decoder.release();
        }
    }
}
