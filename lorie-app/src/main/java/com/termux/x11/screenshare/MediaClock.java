// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.IvParameterSpec;

/** RFC 3550 sender reports relate independent RTP clocks; audio presentation anchors local time. */
final class MediaClock {
    static final class Reports {
        private final SrtpKeys keys;
        private final byte[] salt;
        private final Mac auth;
        private int newest = -1;

        Reports(byte[] material) throws GeneralSecurityException {
            keys = new SrtpKeys(material, 3);    // the host's SRTCP direction: labels 3, 4, 5
            auth = Mac.getInstance("HmacSHA1");
            auth.init(keys.authentication);
            salt = Arrays.copyOf(keys.salt, 16);
        }

        void accept(byte[] data, int length, Mapping target) throws GeneralSecurityException {
            if (length < 42 || (data[0] & 0xc0) != 0x80 || (data[1] & 255) != 200) return;
            ByteBuffer bytes = ByteBuffer.wrap(data, 0, length);
            int firstLength = 4 * (1 + Short.toUnsignedInt(bytes.getShort(2)));
            int end = length - 14;
            if (firstLength < 28 || firstLength > end) return;
            int trailer = bytes.getInt(end);
            int index = trailer & Integer.MAX_VALUE;
            if (index <= newest) return;
            auth.update(data, 0, length - 10);
            if (!MessageDigest.isEqual(Arrays.copyOf(auth.doFinal(), 10),
                    Arrays.copyOfRange(data, length - 10, length))) return;
            int ssrc = bytes.getInt(4);
            byte[] timing = Arrays.copyOfRange(data, 8, 20);
            if (trailer < 0) {
                // SRTCP's counter: RFC 3711 sections 4.1.1 and 4.3.2, with the 31-bit SRTCP index as i
                ByteBuffer nonce = ByteBuffer.wrap(salt.clone());
                nonce.putInt(4, nonce.getInt(4) ^ ssrc);
                nonce.putInt(10, nonce.getInt(10) ^ index);
                Cipher cipher = Cipher.getInstance("AES/CTR/NoPadding");
                cipher.init(Cipher.DECRYPT_MODE, keys.encryption, new IvParameterSpec(nonce.array()));
                timing = cipher.doFinal(timing);
            }
            newest = index;
            ByteBuffer report = ByteBuffer.wrap(timing);
            target.update(ssrc, report.getLong(), report.getInt());
        }
    }

    static final class Mapping {
        private long ntp;
        private int source, rtp;
        private double rate;

        synchronized void update(int ssrc, long nextNtp, int nextRtp) {
            if (ntp != 0 && source == ssrc) {
                double seconds = (nextNtp - ntp) * 0x1.0p-32;
                if (seconds > 0 && seconds < 30) {
                    double measured = (nextRtp - rtp) / seconds;
                    if (measured > 1000 && measured < 200000) rate = measured;
                }
            } else rate = 0;
            source = ssrc;
            ntp = nextNtp;
            rtp = nextRtp;
        }

        synchronized void clear() { ntp=0; rate=0; }

        synchronized int rateHz() { return (int)Math.round(rate); }

        synchronized long time(int ssrc, int stamp, int fallbackRate) {
            double hz = rate > 0 ? rate : fallbackRate;
            if (ntp == 0 || source != ssrc || hz == 0) return 0;
            return ntp + (long)((stamp - rtp) * 0x1.0p32 / hz);
        }
    }

    final Mapping audio = new Mapping(), video = new Mapping();
    interface AudioRelay { boolean send(byte[] au, long startUs, boolean mapped); }
    volatile AudioRelay relay;
    private long originNtp, originNs, videoMappedNs;

    // Project both host clocks onto one monotonic phone timeline. Never mix the
    // local AudioTrack's playout delay into the receiver's timestamps.
    private synchronized long project(long ntp, long now, boolean picture) {
        if (ntp == 0) {
            if (picture) videoMappedNs = 0;
            return 0;
        }
        long ns = originNs + (long)((ntp - originNtp) * (1e9 * 0x1.0p-32));
        if (originNtp == 0 || Math.abs(ns - now) > 2_000_000_000L) {
            originNtp = ntp;
            originNs = ns = now;
            videoMappedNs = 0;
        }
        if (picture) videoMappedNs = now;
        return videoMappedNs != 0 && now - videoMappedNs < 2_000_000_000L ? ns : 0;
    }

    long relayVideo(int ssrc, int stamp, long arrivalNs) {
        long ns = project(video.time(ssrc, stamp, 0), arrivalNs, true);
        return ns == 0 ? arrivalNs : ns;
    }

    boolean relayAudio(byte[] au, int ssrc, int stamp, long now) {
        AudioRelay sink = relay;
        if (sink == null) return false;
        long ns = project(audio.time(ssrc, stamp, 48000), now, false);
        return sink.send(au, (ns == 0 ? now : ns) / 1000, ns != 0);
    }

    private long audioNtp, speakerNs, observedNs;
    private static final long ANCHOR_TTL_NS = 1_000_000_000L;
    private static final long MAX_LEAD_NS = 500_000_000L;
    private static final long MAX_CORRECTION_NS = 10_000_000L;
    private long previousImageNtp, previousDueNs;
    private int previousSource;
    volatile long lastVideoWaitMs, lastSubmitAgeMs;
    private volatile long interactiveNs;
    private volatile long lastSoundNs;
    private volatile long localCostNs=8_000_000L;
    private final long[] pendingPts=new long[32], submittedAt=new long[32];
    private int next;
    synchronized void submitted(long pts,long now) {
        int i=next++ & 31;
        pendingPts[i]=pts;
        submittedAt[i]=now;
    }
    synchronized void released(long pts,long now) {
        for (int n=1;n<=32;n++) {
            int i=(next-n)&31;
            if (pendingPts[i]!=pts || submittedAt[i]==0) continue;
            decoded(now-submittedAt[i]);
            submittedAt[i]=0;
            break;
        }
    }

    // Use completed decoder work, never the time spent waiting for audio.
    void decoded(long elapsedNs) {
        if (!lowDelay || elapsedNs<0 || elapsedNs>80_000_000L) return;
        long sample=Math.max(8_000_000L,Math.min(20_000_000L,elapsedNs+12_000_000L));
        localCostNs+=(sample-localCostNs)/8;
    }

    synchronized long audioTarget(int ssrc,int stamp,long now) {
        if (audioNtp==0 || now-observedNs>ANCHOR_TTL_NS) return 0;
        long image=video.time(ssrc,stamp,0);
        return image==0 ? 0 : projectAudio(image);
    }

    private long projectAudio(long image) {
        return speakerNs+(long)((image-audioNtp)*(1e9*0x1.0p-32));
    }
    volatile boolean lowDelay;
    volatile boolean fastAudio, interactiveVideo;
    volatile boolean splitAudio, nativeAudio, catchUp;

    void interact(long now) {
        if (lowDelay) interactiveNs=now;
    }

    private boolean pressed;
    private int pointerX, pointerY;
    private volatile long lastDragNs;
    private static final long DRAG_GRACE_NS = 200_000_000L;

    synchronized void pointer(int mask, int x, int y, long now) {
        boolean down = (mask & 1) != 0;
        if (down && pressed && (x != pointerX || y != pointerY)) lastDragNs = now;
        pressed = down;
        pointerX = x;
        pointerY = y;
    }

    // Audio may be buffered hundreds of ms ahead. During a drag, let the decoder
    // catch up without skipping reference frames. Grow the sync budget by 1 ms
    // per 5 ms of new video after motion stops instead of freezing for the whole lead.
    long videoDeadline(long firstPacketNs, long dueNs) {
        if (lowDelay) {
            // Bound input advance while audio is live, including an ongoing drag.
            // Silent sessions still use the original immediate drag path.
            long input=interactiveNs;
            long age=input==0 ? Long.MAX_VALUE : firstPacketNs-input;
            long bonus=age>=500_000_000L ? 0 : Math.min(4_000_000L,(500_000_000L-age)/50);
            dueNs=Math.max(firstPacketNs,dueNs-localCostNs-bonus);
            long sound=lastSoundNs;
            if (sound!=0 && firstPacketNs-sound<=ANCHOR_TTL_NS) {
                if (!interactiveVideo || input==0) return dueNs;
                // Recheck even for pictures already waiting when the input arrived.
                // Keep reference frames. Rejoin the speaker timeline at +1 ms per 5 ms.
                long recovery=Math.max(0,age-DRAG_GRACE_NS)/5;
                long budget=splitAudio && !nativeAudio ? 5_000_000L : 0;
                return Math.min(dueNs,firstPacketNs+budget+recovery);
            }
        }
        long drag = lastDragNs;
        if (drag == 0) return dueNs;
        long elapsed = firstPacketNs - drag - DRAG_GRACE_NS;
        return Math.min(dueNs, firstPacketNs + Math.max(0, elapsed / 5));
    }

    synchronized void played(int ssrc, int stamp, long presentationNs, long now) {
        audioNtp = audio.time(ssrc, stamp, 48000);
        lastSoundNs=audioNtp==0 ? 0 : now;
        speakerNs = presentationNs;
        observedNs = now;
    }

    synchronized void resetPlayout() {
        audioNtp = previousImageNtp = 0;
        lastSoundNs=previousDueNs=observedNs=speakerNs=0;
    }

    // Only the local decoder follows the speaker. When the first hardware timestamp
    // arrives after silence, stepping straight to it parks the RTP reader for the
    // entire audio lead. Slew the deadline in sender time, not reader time: the
    // reader itself sleeps until this deadline and may have a backlog afterwards.
    synchronized long presentAt(int ssrc, int stamp, long now) {
        boolean anchored = audioNtp != 0 && now - observedNs <= ANCHOR_TTL_NS;
        if (!anchored && previousImageNtp == 0) return now;
        long imageNtp = video.time(ssrc, stamp, 0);
        long step = (long)((imageNtp - previousImageNtp) * (1e9 * 0x1.0p-32));
        long due = now;
        if (imageNtp != 0 && previousImageNtp != 0 && previousSource == ssrc
                && step >= 0 && step <= ANCHOR_TTL_NS) {
            long expected = previousDueNs + step;
            if (anchored) {
                long target = projectAudio(imageNtp);
                // Same 1:5 recovery as after a drag. A sparse desktop must not
                // accumulate a whole buffer's worth of credit during idle time.
                due = Math.min(target, expected + Math.min(step / 5, MAX_CORRECTION_NS));
            }
            // Drain queued pictures at up to twice their cadence on loss of the
            // anchor, rather than submitting the entire queue in one burst.
            if (step <= MAX_LEAD_NS) due = Math.max(due, expected - step / 2);
            due = Math.max(now, Math.min(now + MAX_LEAD_NS, due));
        }
        previousImageNtp = (anchored || due > now) ? imageNtp : 0;
        previousSource = ssrc;
        previousDueNs = due;
        return due;
    }
}
