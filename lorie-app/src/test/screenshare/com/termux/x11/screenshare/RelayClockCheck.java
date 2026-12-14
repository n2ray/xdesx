package com.termux.x11.screenshare;

public final class RelayClockCheck {
    private static void check(boolean ok) { if (!ok) throw new AssertionError(); }
    public static void main(String[] args) {
        MediaClock clock = new MediaClock();
        long now = 9_000_000_000L, ntp = 0x7fffffff00000000L;
        byte[] au = {1, 2, 3};
        long[] audio = new long[1];
        boolean[] ready = new boolean[1];
        clock.relay = (data, pts, mapped) -> {
            check(data == au);
            audio[0] = pts;
            ready[0] = mapped;
            return true;
        };
        check(clock.relayVideo(3, 0, now) == now);
        check(clock.relayAudio(au, 7, 0, now) && !ready[0]);
        // Independent random RTP origins, timestamp wrap and a 24 kHz video clock.
        int a = 0xffffff80, v = 0xffffe000;
        clock.audio.update(7, ntp, a);
        clock.video.update(3, ntp, v);
        clock.video.update(3, ntp + (1L << 32), v + 24000);
        long picture = clock.relayVideo(3, v + 24000, now);
        check(clock.relayAudio(au, 7, a + 48000 + 960, now + 86_000_000L));
        check(ready[0] && Math.abs(audio[0] - picture / 1000 - 20000) <= 1);
        // Packet arrival jitter must not become lip-sync error.
        check(clock.relayAudio(au, 7, a + 48000 + 1440, now + 87_000_000L));
        check(Math.abs(audio[0] - picture / 1000 - 30000) <= 1);
        check(clock.relayAudio(au, 8, 0, now) && !ready[0]);
        check(clock.relayVideo(8, 42, now) == now);
        check(clock.relayAudio(au, 7, a, now) && !ready[0]);
        clock.relay = null;
        check(!clock.relayAudio(au, 7, a, now));
    }
}
