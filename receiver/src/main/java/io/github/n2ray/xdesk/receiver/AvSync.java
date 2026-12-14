package io.github.n2ray.xdesk.receiver;

import java.nio.ByteBuffer;

/** A receiver-monotonic estimate of playout at a media PTS. Positive error means audio is late. */
final class AvSync {
    private static final long STALE = 250_000_000L;
    private long anchor, updated, since, sum, absolute;
    private int mode, samples, within, peak, adjusted;

    synchronized int mode() { return mode; }

    synchronized void reset() {
        mode = samples = within = peak = adjusted = 0;
        updated = since = sum = absolute = 0;
    }

    // 0: ordinary phone audio, 1: Mac arrival clock, 2: common SR, 3: SR + hardware timestamp.
    synchronized void block(int source, long ptsUs, long endNs, long now, int changed) {
        long next = endNs - ptsUs * 1000;
        if (updated == 0 || (mode >= 2) != (source >= 2) || now - updated > STALE
                || Math.abs(next - anchor) > 100_000_000L) {
            anchor = next;
            since = now;
        } else anchor += (next - anchor) / 8;
        updated = now;
        adjusted += changed;
        mode = source;
    }

    synchronized long deadline(long ptsUs, long now, long interaction) {
        if (updated == 0 || now - updated > STALE || ptsUs <= 0) return 0;
        long delay = ptsUs * 1000 + anchor - now;
        if (delay <= 0 || delay > STALE) return 0;
        long limit = mode >= 2 ? 48_000_000L : 8_000_000L;
        if (interaction != 0) {
            long idle = now - interaction - 200_000_000L;
            if (idle <= 0) return 0;
            limit = Math.min(limit, idle / 5);
        }
        return now + Math.min(delay, limit);
    }

    synchronized void rendered(long ptsUs, long when) {
        if (mode < 2 || ptsUs <= 0 || ptsUs == Long.MAX_VALUE || when < since
                || Math.abs(when - updated) > STALE) return;
        long error = ptsUs * 1000 + anchor - when;
        if (Math.abs(error) > 1_000_000_000L) return;
        int us = (int)(error / 1000);
        sum += us;
        absolute += Math.abs(us);
        peak = Math.max(peak, Math.abs(us));
        if (Math.abs(error) <= 20_000_000L) within++;
        samples++;
    }

    synchronized byte[] report(int epoch) {
        int n = Math.max(1, samples);
        byte[] result = ByteBuffer.allocate(32).putInt(epoch).putInt(mode).putInt(samples)
                .putInt((int)(sum / n)).putInt((int)(absolute / n)).putInt(peak)
                .putInt(within).putInt(adjusted).array();
        sum = absolute = samples = within = peak = adjusted = 0;
        return result;
    }
}
