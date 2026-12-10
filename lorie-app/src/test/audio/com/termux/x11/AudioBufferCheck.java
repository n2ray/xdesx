package com.termux.x11;

/**
 * The audio buffer policy on a JVM (lorie-app/src/test/audio/run.sh): what AudioBuffer decides about the track's size,
 * as a stream would meet it. The numbers are the phone's own: a 256-frame period at 48 kHz and a 192-frame native
 * mixer buffer, 120 s of quiet between shrinks.
 */
public final class AudioBufferCheck {
    private static final int PERIOD = 256, RATE = 48000, NATIVE = 192;
    private static int checks;

    public static void main(String[] args) {
        startsAtTheFloor();
        growsByHalfAgainUpToTheCap();
        givesAPeriodBackAfterAQuietWindow();
        keepsTheSizeThatHeldWhenAProbeUnderruns();
        leavesRoomForTheDeviceDelayUnderTheBar();
        holdsANativeMixerBufferUnderTheFloor();
        takesTheDevicesFloorWhenItGivesMore();
        System.out.println("AudioBufferCheck: " + checks + " checks ok");
    }

    /** Three periods, 16 ms: the smallest buffer, and a stream that never underruns never pays more. */
    private static void startsAtTheFloor() {
        AudioBuffer b = new AudioBuffer(PERIOD, RATE, NATIVE);
        b.device(15, 3);
        check("starts at 3 periods", b.periods() == 3);
    }

    /** 3 -> 5 -> 7 and no further: half again per underrun, and the cap is what the bar allows (40 ms). */
    private static void growsByHalfAgainUpToTheCap() {
        AudioBuffer b = new AudioBuffer(PERIOD, RATE, NATIVE);
        b.device(15, 3);                                     // a track that could hold 80 ms
        long t = 1_000;
        check("3 -> 5 on an underrun", b.underran(t) && b.periods() == 5);
        check("5 -> 7 on an underrun", b.underran(t += 5_000) && b.periods() == 7);
        check("7 is the cap", !b.underran(t += 5_000) && b.periods() == 7);
        check("the cap is under 40 ms", b.periods() * 1000 / RATE <= AudioBuffer.CAP_MS);
    }

    /** Two quiet minutes give one period back, never below the floor, and only after two quiet minutes. */
    private static void givesAPeriodBackAfterAQuietWindow() {
        AudioBuffer b = new AudioBuffer(PERIOD, RATE, NATIVE);
        b.device(15, 3);
        long t = 1_000;
        b.underran(t);
        b.underran(t += 5_000);
        check("7 before the quiet window", b.periods() == 7);
        check("nothing shrinks before a quiet window", !b.settle(t + AudioBuffer.QUIET_MS - 1) && b.periods() == 7);
        check("a period back after a quiet window", b.settle(t + AudioBuffer.QUIET_MS) && b.periods() == 6);
        for (int i = 0; i < 10; i++) b.settle(t += AudioBuffer.QUIET_MS);
        check("shrinking stops at the floor", b.periods() == 3);
    }

    /**
     * 3 -> 5, quiet, 4, and the probe underruns: back to 5, and 5 is then the floor, so the stream settles there
     * instead of probing into the same underrun every two minutes (the rule that took 80 minutes to recover).
     */
    private static void keepsTheSizeThatHeldWhenAProbeUnderruns() {
        AudioBuffer b = new AudioBuffer(PERIOD, RATE, NATIVE);
        b.device(15, 3);
        long t = 1_000;
        b.underran(t);                                       // 3 was too small: 5
        t += AudioBuffer.QUIET_MS;
        check("the probe: 5 -> 4", b.settle(t) && b.periods() == 4);
        t += 30_000;                                         // within PROBE_MS
        check("the probe underruns: back to 5, the size that held", b.underran(t) && b.periods() == 5);
        for (int i = 0; i < 10; i++) t += AudioBuffer.QUIET_MS / 2;
        b.settle(t);
        check("5 is the floor now: no more probing below it", b.periods() == 5);
        t += AudioBuffer.QUIET_MS;
        b.settle(t);
        check("and it stays there", b.periods() == 5);
    }

    /**
     * The reported latency is the buffer plus the device's own delay, and the bar is 75 ms: at the cap with the 25 ms
     * this phone's speaker path adds, the policy is 12 ms under it.
     */
    private static void leavesRoomForTheDeviceDelayUnderTheBar() {
        AudioBuffer b = new AudioBuffer(PERIOD, RATE, NATIVE);
        b.device(15, 3);
        long t = 1_000;
        while (b.underran(t += 5_000)) { }
        int ms = b.periods() * 1000 / RATE + 25;
        check("cap + 25 ms of device delay = " + ms + " ms, under the 75 ms bar", ms < 75);
    }

    /** A device whose mixer buffer is longer than our period needs the track to hold it: 1024 frames is 4 periods. */
    private static void holdsANativeMixerBufferUnderTheFloor() {
        AudioBuffer b = new AudioBuffer(PERIOD, RATE, 1024);
        b.device(15, 6);
        check("a 1024-frame mixer buffer puts the floor at 6 periods", b.periods() == 6);
        check("and it is a floor, not a probe target", !b.settle(1_000_000));
    }

    /** A deep-buffer device that gives more than it was asked for has no smaller size: that is where growth stops. */
    private static void takesTheDevicesFloorWhenItGivesMore() {
        AudioBuffer b = new AudioBuffer(PERIOD, RATE, NATIVE);
        b.device(15, 15);                                    // asked for 3, the device holds 15
        check("the device's own size becomes the floor", b.periods() == 15);
        check("a stream at the device's size grows no further", !b.underran(1_000) && b.periods() == 15);
    }

    private static void check(String what, boolean ok) {
        checks++;
        if (!ok) throw new AssertionError(what);
    }
}
