package io.github.n2ray.xdesk.receiver;

import java.nio.ByteBuffer;

/** A receiver-monotonic estimate of playout at a media PTS. Positive error means audio is late. */
final class AvSync {
    private static final long STALE = 250_000_000L;
    private long anchor, updated, since, sum, absolute;
    private int mode, samples, within, peak, adjusted;
    private static final long INITIAL = 56_000_000L, MAX_HOLD = 112_000_000L;
    private long limit = INITIAL, feedbackNs, filtered, correction;

    private void resetFeedback() {
        limit = INITIAL;
        feedbackNs = filtered = correction = 0;
    }

    // Never trade the entire jitter reserve for a better lip-sync score.
    synchronized int target(int base, long now) {
        if (mode < 2 || feedbackNs == 0 || now - feedbackNs > STALE) return base;
        return Math.max(28, Math.min(60, base - (int)(filtered / 3_000_000L)));
    }

    synchronized int holdLimitMs() { return (int)(limit / 1_000_000L); }

    synchronized int mode() { return mode; }

    synchronized void reset() {
        mode = samples = within = peak = adjusted = 0;
        updated = since = sum = absolute = 0;
        resetFeedback();
    }

    // 0: ordinary phone audio, 1: Mac arrival, 2/3: Mac SR, 4/5: Linux
    // monotonic display clock. Odd mapped modes use the track timestamp.
    synchronized void block(int source, long ptsUs, long endNs, long now, int changed) {
        long next = endNs - ptsUs * 1000;
        if (updated == 0 || mode / 2 != source / 2 || now - updated > STALE
                || Math.abs(next - anchor) > 100_000_000L) {
            anchor = next;
            since = now;
            resetFeedback();
        } else anchor += (next - anchor) / 8;
        updated = now;
        adjusted += changed;
        mode = source;
    }

    synchronized long deadline(long ptsUs, long now, long interaction) {
        if (updated == 0 || now - updated > STALE || ptsUs <= 0) return 0;
        long delay = ptsUs * 1000 + anchor - now;
        if (delay <= 0 || delay > STALE) return 0;
        // The separate Mac cursor is posted immediately. Its motion must not
        // invalidate the movie clock or force every video frame to present early.
        if (mode >= 2) {
            long ceiling = limit;
            // Keep Linux drags responsive. Ramp back to the movie clock after
            // motion instead of freezing a frame on the first quiet callback.
            if (mode >= 4 && interaction != 0) {
                long idle = Math.max(0, now - interaction - 80_000_000L);
                ceiling = Math.min(limit, 16_000_000L + idle / 3);
            }
            long hold = Math.min(delay + correction, ceiling);
            return hold <= 0 ? 0 : now + hold;
        }
        long limit = 8_000_000L;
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
        // Keep outliers in telemetry, but never let a stalled frame steer playback.
        if (Math.abs(error) <= 150_000_000L && when > feedbackNs) {
            filtered += (error - filtered) / 6;
            if (when - feedbackNs >= 50_000_000L) {
                feedbackNs = when;
                if (filtered > 8_000_000L) limit = Math.min(MAX_HOLD, limit + 4_000_000L);
                else if (filtered < -8_000_000L) limit = Math.max(INITIAL, limit - 2_000_000L);
                // Compensate for scheduling/display quantization, with anti-windup.
                long step = Math.max(-1_000_000L, Math.min(1_000_000L, filtered / 8));
                correction = Math.max(-12_000_000L, Math.min(8_000_000L, correction + step));
            }
        }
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
