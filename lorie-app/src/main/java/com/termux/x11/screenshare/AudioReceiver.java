// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.AudioTimestamp;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Process;
import android.os.SystemClock;
import android.util.Log;

import com.termux.x11.AudioRoute;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.security.GeneralSecurityException;
import java.util.TreeMap;
import java.util.concurrent.ArrayBlockingQueue;

import static com.termux.x11.screenshare.AudioPlayout.FRAME;
import static com.termux.x11.screenshare.AudioPlayout.MAX_GAP;
import static com.termux.x11.screenshare.AudioPlayout.PRIME_FRAMES;
import static com.termux.x11.screenshare.AudioPlayout.RATE;

/** M4 mode 8: a complete 480-sample AAC-ELD/SBR stereo AU per authenticated PT 101 packet. */
final class AudioReceiver {
    private static final int CHANNELS = 2, BYTES_PER_FRAME = CHANNELS * 2;
    // AudioSpecificConfig from the M4 aacf@48000#480 stereo encoder.
    private static final byte[] CONFIG = {(byte)0xf8,(byte)0xe6,0x51,0x34,(byte)0xe0,0};
    // One silent AU emitted by the M4 with this format. Preserve sample time on short losses.
    private static final byte[] SILENCE = {0, 0x68, 0x34, 0};
    private static final int MAX_PENDING = 32;
    private static final String TAG = "XdesxShareAudio";
    private final Context context;
    private final MacMediaPort socket;
    private final InetAddress host;
    private final MediaClock clock;
    /** Run once when the Mac's sound turns out not to be the one format this build plays. */
    private final Runnable unsupported;
    private MediaClock.Reports reports;
    private volatile SrtpStream incoming;
    private volatile boolean closed;
    private volatile Thread worker;
    volatile int underruns;
    /** Failures in a row, each after some sound had played: the audio service or the output went away for a moment. */
    private int failures;
    /** Since the media configuration: packets, their octets, when the first came, what SRTP refused. For DETACH. */
    private volatile int packets, rejected;
    private volatile long bytes, firstNs, keyAtNs;

    /** The sound as the DETACH line reads it: the same shape as the picture's, so one line tells both streams' story. */
    String received() {
        return "rtp=" + packets + " rejected=" + rejected + " bytes=" + bytes
                + " first=" + (firstNs == 0 ? "-" : (firstNs - keyAtNs) / 1000000 + "ms");
    }

    AudioReceiver(Context context, MacMediaPort socket, InetAddress host, MediaClock clock, Runnable unsupported) {
        this.clock = clock;
        this.context = context;
        this.socket = socket;
        this.host = host;
        this.unsupported = unsupported;
    }

    synchronized void setKey(byte[] key) throws GeneralSecurityException {
        if (closed) return;
        if (clock.lowDelay) {
            if (worker!=null) suspend();
            clock.audio.clear();
            clock.resetPlayout();
        }
        reports = new MediaClock.Reports(key);
        incoming = new SrtpStream(key);
        packets=0; rejected=0; bytes=0; firstNs=0; keyAtNs=System.nanoTime();
        if (worker == null) {
            worker = new Thread(this::receive, "screen-sharing-audio");
            worker.start();
        }
    }

    synchronized void close() {
        closed = true;
        suspend();
    }

    synchronized void suspend() {
        socket.receiver=null;
        incoming=null;
        Thread previous=worker;
        worker=null;
        clock.resetPlayout();
        if (previous!=null) previous.interrupt();
    }

    // Keep silent desktops interactive. Expire the presentation anchor after one second of silence.
    private static boolean audible(ByteBuffer pcm) {
        for (int i = pcm.position(); i + 1 < pcm.limit(); i += 16) {
            int sample = (pcm.get(i) & 255) | (pcm.get(i + 1) << 8);
            if (Math.abs(sample) > 32) return true;
        }
        return false;
    }

    // One writer on the UDP reader. Measure arrivals before the decoder or a
    // blocking track write can delay the consumer. Never log packet contents.
    private final class Inbox implements MacMediaPort.Receiver {
        final ArrayBlockingQueue<byte[]> queue = new ArrayBlockingQueue<>(256);
        private SrtpStream stream;
        final AudioPlayout.Arrivals arrivals = new AudioPlayout.Arrivals();
        volatile long drops;

        @Override public void packet(byte[] buffer, int length, long time) {
            if (packets == 0) firstNs = time;
            packets++;
            bytes += length;
            if (length >= 23 && (buffer[1] & 127) == 101) {
                SrtpStream key = incoming;
                if (stream != key) {
                    stream = key;
                    arrivals.resetStream();
                }
                arrivals.record((buffer[2] & 255) << 8 | (buffer[3] & 255), time);
            }
            if (!queue.offer(java.util.Arrays.copyOf(buffer, length))) drops++;
        }
    }

    private void receive() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
        MediaCodec decoder = null;
        AudioTrack track = null;
        MacPcmPlayer player=null;
        long frames = 0, written = 0, lost = 0, late = 0;
        long decoded = 0, lastInputUs = -1;
        boolean again = false;
        try {
            Inbox inbox = new Inbox();
            synchronized (this) {
                if (Thread.currentThread()!=worker) return;
                socket.receiver = inbox;
            }
            MediaFormat format = MediaFormat.createAudioFormat("audio/mp4a-latm", RATE, CHANNELS);
            format.setByteBuffer("csd-0", ByteBuffer.wrap(CONFIG));
            decoder = MediaCodec.createDecoderByType("audio/mp4a-latm");
            decoder.configure(format, null, null, 0);
            decoder.start();
            AudioRoute route=AudioRoute.forScreenSharing(context);
            if (clock.splitAudio) {
                Thread owner=Thread.currentThread();
                player=new MacPcmPlayer(route,clock.nativeAudio,clock.catchUp,new MacPcmPlayer.Sink() {
                    public void anchor(int source,int stamp,long due,long now,long decodedAt) {
                        synchronized (AudioReceiver.this) {
                            if (worker==owner) clock.played(source,stamp,due,now);
                        }
                    }
                    public void reset(int count) {
                        synchronized (AudioReceiver.this) {
                            if (worker!=owner) return;
                            underruns+=count;
                            clock.resetPlayout();
                        }
                    }
                });
                player.start();
            } else {
                int mask = AudioFormat.CHANNEL_OUT_STEREO;
                int pcm = AudioFormat.ENCODING_PCM_16BIT;
                int min = AudioTrack.getMinBufferSize(RATE, mask, pcm);
                track = new AudioTrack.Builder()
                        .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                                .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build())
                        .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE)
                                .setChannelMask(mask).setEncoding(pcm).build())
                        .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                        .setBufferSizeInBytes(Math.max(min, AudioPlayout.TRACK_FRAMES * CHANNELS * 2)).build();
            }
            MacAudioBuffer buffer=player==null && clock.lowDelay ? new MacAudioBuffer(clock.fastAudio) : null;
            if (buffer!=null) buffer.apply(track);
            MacPlayout playout=new MacPlayout();
            int reportedUnderruns=0;
            AudioRoute.Playback playback=player==null ? route.playback(track) : null;
            boolean playing = false, forwarding = false;
            long relayed = 0;
            long quietSince = 0;
            long started = SystemClock.elapsedRealtime();
            boolean said = false;


            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            SrtpStream current = null;
            TreeMap<Long, byte[]> pending = new TreeMap<>();
            long expected = -1, originIndex = 0;
            AudioPlayout.Gap reorder = new AudioPlayout.Gap();
            long shortened = 0, concealed = 0, lastFeedNs = 0, maxFeedGapNs = 0;
            int originStamp = 0, ssrc = 0;
            AudioTimestamp hardware = new AudioTimestamp();
            long nextTiming = 0;
            AudioPlayout.Recovery recovery = new AudioPlayout.Recovery();
            int pollMs = AudioPlayout.POLL_MS, quickPolls = 0;
            long nextRoute = 0, nextReport = SystemClock.elapsedRealtime()+10000;
            while (Thread.currentThread()==worker) {
                if (player!=null) player.check();
                byte[] storage=inbox.queue.poll(pollMs,java.util.concurrent.TimeUnit.MILLISECONDS);
                pollMs = AudioPlayout.POLL_MS;
                boolean submitted = false;
                boolean received=storage!=null;
                SrtpStream key = incoming;
                if (received && key != null && storage.length >= 2
                        && (storage[1] & 255) == 200) {
                    synchronized (this) {
                        if (worker!=Thread.currentThread()) return;
                        if (key==incoming) reports.accept(storage, storage.length, clock.audio);
                    }
                }
                if (received && key != null
                        && storage.length >= 23 && (storage[1] & 127) == 101) {
                    SrtpStream.Payload au = key.open(storage, storage.length);
                    rejected = key.rejected;
                    if (au != null) {
                        if (key != current) {
                            current = key;
                            pending.clear();
                            expected = au.index;
                            originIndex = au.index;
                            ByteBuffer header = ByteBuffer.wrap(storage);
                            originStamp = header.getInt(4);
                            ssrc = header.getInt(8);
                            reorder.active = false;
                        }
                        if (au.index < expected || pending.putIfAbsent(au.index, au.data) != null) late++;
                        if (pending.size() > MAX_PENDING) {
                            long skipped = pending.lastKey() - expected;
                            expected = pending.lastKey();
                            pending.headMap(expected).clear();
                            late += skipped;
                            reorder.active = false;
                        }
                    }
                }
                while (!pending.isEmpty() && Thread.currentThread()==worker) {
                    long gap = pending.firstKey() - expected;
                    if (gap > 0) {
                        long now = SystemClock.elapsedRealtime();
                        if (!reorder.active) {
                            int wait = forwarding ? 20 : AudioPlayout.REORDER_MS;
                            if (!forwarding && player!=null && player.playing) {
                                wait=Math.min(20,player.depth()*10);
                                if (wait<AudioPlayout.REORDER_MS) shortened++;
                            } else if (!forwarding && playing) {
                                wait = AudioPlayout.gapWaitMs(written / BYTES_PER_FRAME,
                                        track.getPlaybackHeadPosition());
                                if (wait < AudioPlayout.REORDER_MS) shortened++;
                            }
                            reorder.start(now, wait);
                        }
                        // A reordered packet may already be in the local FIFO.
                        // Inspect queued arrivals before declaring a loss.
                        if (reorder.waitForPacket(now, pending.size(), forwarding ? 0 : inbox.queue.size())) break;
                        if (gap > MAX_GAP) {
                            lost += gap;
                            expected += gap;
                            continue;
                        }
                    }
                    long sample = Integer.toUnsignedLong(originStamp) + (expected - originIndex) * FRAME;
                    byte[] data = gap == 0 ? pending.get(expected) : SILENCE;
                    if (clock.relayAudio(data, ssrc, (int)sample, System.nanoTime())) {
                        if (!forwarding) {
                            if (player!=null) player.flush();
                            else {
                                if (playing) track.pause();
                                track.flush();
                            }
                            decoder.flush();
                            lastInputUs = -1;
                            synchronized (this) {
                                if (worker == Thread.currentThread()) clock.resetPlayout();
                            }
                            written = quietSince = lastFeedNs = playout.primeBase = 0;
                            playing = false;
                            forwarding = true;
                        }
                        relayed++;
                    } else {
                        if (forwarding) {
                            forwarding = false;
                            started = SystemClock.elapsedRealtime();
                        }
                        int index = decoder.dequeueInputBuffer(1000);
                        if (index < 0) break;
                        ByteBuffer in = decoder.getInputBuffer(index);
                        int size = data.length <= in.remaining() ? data.length : 0;
                        if (size > 0) in.put(data);
                        long ptsUs = sample * 1000000L / RATE;
                        decoder.queueInputBuffer(index, 0, size, ptsUs, 0);
                        if (size > 0) {
                            lastInputUs = ptsUs;
                            submitted = true;
                        }
                    }
                    if (gap == 0) pending.remove(expected);
                    if (gap > 0) { lost++; concealed++; }
                    else reorder.active = false;
                    frames++;
                    expected++;
                }
                // A short reserve cannot afford another full 10 ms UDP poll when
                // the codec finishes just after submission. Borrow up to 2 ms
                // from the existing poll budget only while the inbox is empty.
                boolean recovering = recovery.active(inbox.arrivals.stalls, frames, playing);
                boolean prompt = (player!=null || (buffer!=null && buffer.fast())) && !forwarding;
                int waitMs = AudioPlayout.decoderWaitMs(recovering || prompt, submitted, !pending.isEmpty(), inbox.queue);
                while (!forwarding && Thread.currentThread() == worker) {
                    int i = decoder.dequeueOutputBuffer(info, waitMs * 1000L);
                    if (i < 0) {
                        if (i == MediaCodec.INFO_TRY_AGAIN_LATER) {
                            pollMs -= waitMs;
                            // Drain a late codec result without sleeping for a whole AU.
                            // No busy polling when the sender is silent.
                            if (player!=null && clock.nativeAudio) {
                                if (submitted && waitMs>0) quickPolls=3;
                                if (quickPolls>0) {
                                    quickPolls--;
                                    pollMs=quickPolls==0 ? AudioPlayout.POLL_MS-4 : 1;
                                }
                            }
                        }
                        break;
                    }
                    quickPolls=0;
                    waitMs = 0;
                    try {
                        ByteBuffer out = decoder.getOutputBuffer(i);
                        if (info.size<=0) continue;
                        decoded++;
                        // The Mac sends audio all the time: after 1 s of silence stop the track instead of playing
                        // zeros (HyperOS flagged 'long time zero data'); decoding goes on, so timing stays right
                        // Never start the mixer solely to play the initial silence.
                        // Once priming begins, include all samples, even a silent tail.
                        if (!playing && AudioPlayout.skipInitial(out, written, quietSince)) continue;
                        long quietNow = SystemClock.elapsedRealtime();
                        boolean hasSound = audible(out);
                        if (hasSound) quietSince = 0;
                        else if (quietSince == 0) quietSince = quietNow;
                        if (quietSince != 0 && quietNow - quietSince >= 1000) {
                            if (player!=null) {
                                if (written!=0) player.flush();
                                written=0;
                            } else if (buffer==null ? playing : MacPlayout.hasPcm(playing,written)) {
                                if (playing) track.pause();
                                track.flush();
                                playing=false;
                                written = lastFeedNs = playout.primeBase = 0;
                                if (buffer!=null) synchronized (this) {
                                    if (worker!=Thread.currentThread()) return;
                                    clock.resetPlayout();
                                }
                                if (buffer!=null && buffer.observe(track.getUnderrunCount(),quietNow,true))
                                    buffer.apply(track);
                            }
                            continue;
                        }
                        long now = System.nanoTime();
                        if (lastFeedNs != 0) maxFeedGapNs = Math.max(maxFeedGapNs, now - lastFeedNs);
                        lastFeedNs = now;
                        if (player!=null) {
                            int sample=(int)((info.presentationTimeUs*RATE+500000)/1000000);
                            written+=out.remaining();
                            player.offer(out,ssrc,sample,hasSound);
                            continue;
                        }
                        long framesWritten=written/BYTES_PER_FRAME;
                        if (buffer!=null && playing) {
                            int count=track.getUnderrunCount();
                            if (count>reportedUnderruns) {
                                synchronized (this) {
                                    if (worker!=Thread.currentThread()) return;
                                    underruns+=count-reportedUnderruns;
                                    reportedUnderruns=count;
                                    clock.resetPlayout();
                                }
                                if (buffer.observe(count,quietNow,false)) buffer.apply(track);
                                if (playout.refill(count,framesWritten,track.getPlaybackHeadPosition(),
                                        track.getBufferSizeInFrames())) {
                                    track.pause();
                                    playing=false;
                                }
                            }
                            if (playout.stale(now)) {
                                synchronized (this) {
                                    if (worker!=Thread.currentThread()) return;
                                    clock.resetPlayout();
                                }
                                playout.start(now);
                            }
                        }
                        if (playing && now >= nextTiming && hasSound && track.getTimestamp(hardware) &&
                                (buffer==null || playout.advancing(hardware.framePosition,hardware.nanoTime,framesWritten,now))) {
                            long due = buffer==null ? hardware.nanoTime + (framesWritten - hardware.framePosition) * 1000000000L / RATE
                                    : playout.speakerTime(framesWritten);
                            if (Math.abs(due - now) < 500000000L) {
                                int sample = (int)((info.presentationTimeUs * RATE + 500000) / 1000000);
                                // A suspended worker must not re-anchor its replacement.
                                synchronized (this) {
                                    if (worker == Thread.currentThread()) clock.played(ssrc, sample, due, now);
                                }
                            }
                            nextTiming = now + 50000000L;
                        }
                        // The playhead can still be moving when pause returns. The
                        // refill base excludes at most one AU left from the old run.
                        while (Thread.currentThread()==worker && out.hasRemaining()) {
                            int n = track.write(out, out.remaining(), AudioTrack.WRITE_BLOCKING);
                            if (n <= 0) throw new IOException("AudioTrack write " + n);
                            written += n;
                            if (!playing && written / BYTES_PER_FRAME - playout.primeBase >= (buffer==null ? PRIME_FRAMES : buffer.primeFrames())) {
                                if (worker!=Thread.currentThread()) return;
                                playout.start(System.nanoTime());
                                track.play();
                                playing = true;
                            }
                        }
                    } finally { decoder.releaseOutputBuffer(i,false); }
                    if (info.size > 0 && AudioPlayout.feedNext(recovering,
                            lastInputUs - info.presentationTimeUs, inbox.queue)) break;
                }
                // The Mac sends one format (AAC-ELD/SBR, 48 kHz, stereo). Any other decodes to nothing, which used to
                // show only as a silent session: say it once, with the numbers, instead of leaving it to be guessed.
                if (!forwarding && !said && frames > relayed && decoded == 0 && SystemClock.elapsedRealtime() - started > 5000) {
                    said = true;
                    Log.w(TAG, "AUDIO_UNSUPPORTED au=" + frames + " pcm=0: the Mac's sound is not AAC-ELD 48 kHz stereo");
                    unsupported.run();
                }
                long now = SystemClock.elapsedRealtime();
                if (now >= nextRoute) {
                    if (buffer!=null && buffer.observe(track.getUnderrunCount(),now,false))
                        buffer.apply(track);
                    if (player==null) playback.check(track, track.getRoutedDevice());
                    nextRoute = now + 500;
                }
                if (now >= nextReport) {
                    Log.i(TAG,"au="+frames+" direct="+forwarding+" direct_au="+relayed+" pcmFrames="+written/BYTES_PER_FRAME+" lost="+lost+" late="+late
                            +" audioHz="+clock.audio.rateHz()+" videoHz="+clock.video.rateHz()+" videoWaitMs="+clock.lastVideoWaitMs
                            +" rtpToSubmitMs="+clock.lastSubmitAgeMs+" underruns="+(player==null ? track.getUnderrunCount() : player.underruns)
                            +" playHead="+(player==null ? Integer.toUnsignedLong(track.getPlaybackHeadPosition()) : -1)
                            +" pcmDrops="+(player==null ? 0 : player.drops)
                            +" queueDrops="+inbox.drops+" rejected="+rejected+" concealed="+concealed
                            +" shortWaits="+shortened+" arrivalGaps="+inbox.arrivals.gaps+" reordered="+inbox.arrivals.reordered
                            +" arrivalStalls="+inbox.arrivals.stalls+" lastStallMs="+inbox.arrivals.lastStallMs
                            +" peakArrivalStallMs="+inbox.arrivals.takePeakMs()
                            +" maxFeedGapMs="+maxFeedGapNs/1_000_000L);
                    maxFeedGapNs = 0;
                    nextReport = now + 10000;
                }
            }
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
        } catch (IOException | GeneralSecurityException | RuntimeException failure) {
            if (!closed && worker==Thread.currentThread()) {
                Log.w(TAG,"Audio playback stopped",failure);
                if (frames > 0) failures = 0;
                // A decoder that never took one access unit: no AAC-ELD decoder here, or the sound is not what it says
                again = (frames > 0 || failures > 0) && failures++ < 10;
                if (frames == 0 && !again) {
                    Log.w(TAG, "AUDIO_UNSUPPORTED decoder=" + failure);
                    unsupported.run();
                }
            }
        } finally {
            if (player!=null) player.close();
            if (track != null) track.release();
            if (decoder != null) decoder.release();
            finished(again);
        }
    }

    /** A worker that ended by itself must not stay the worker: setKey would start no other, and the Mac stays silent. */
    private synchronized void finished(boolean again) {
        if (Thread.currentThread() != worker) return; // suspend() or a new one was first
        socket.receiver = null;
        worker = null;
        clock.resetPlayout();
        if (!again || closed) return;
        worker = new Thread(() -> {
            try { Thread.sleep(1000); } catch (InterruptedException suspended) { return; }
            receive();
        }, "screen-sharing-audio");
        worker.start();
    }
}
