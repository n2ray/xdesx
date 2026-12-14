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
    volatile long lastVideoWaitMs, lastSubmitAgeMs;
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
        long drag = lastDragNs;
        if (drag == 0) return dueNs;
        long elapsed = firstPacketNs - drag - DRAG_GRACE_NS;
        return Math.min(dueNs, firstPacketNs + Math.max(0, elapsed / 5));
    }

    synchronized void played(int ssrc, int stamp, long presentationNs) {
        audioNtp = audio.time(ssrc, stamp, 48000);
        speakerNs = presentationNs;
        observedNs = System.nanoTime();
    }

    synchronized long presentAt(int ssrc, int stamp, long now) {
        long imageNtp = video.time(ssrc, stamp, 0);
        if (audioNtp == 0 || imageNtp == 0 || now - observedNs > 1_000_000_000L) return now;
        long delta = (long)((imageNtp - audioNtp) * (1e9 * 0x1.0p-32));
        return Math.max(now, Math.min(now + 500_000_000L, speakerNs + delta));
    }
}
