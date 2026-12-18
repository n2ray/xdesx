package com.termux.x11.screenshare;

/** Only a picture that is magenta all over counts as a sleeping Mac's. */
public final class SleepPictureCheck {
    private static void expect(boolean ok, String what) { if (!ok) throw new AssertionError(what); }

    public static void main(String[] args) {
        int[] p = new int[144];
        java.util.Arrays.fill(p, 0xffff00ff);
        expect(ScreenShareSession.asleepPicture(p), "magenta");
        java.util.Arrays.fill(p, 0xfff80af4);
        expect(ScreenShareSession.asleepPicture(p), "magenta, rounded by the codec");
        p[70] = 0xff000000;
        expect(!ScreenShareSession.asleepPicture(p), "one other pixel");
        for (int other : new int[] {0xff000000, 0xffffffff, 0xffff0000, 0xff0000ff, 0xffff80ff}) {
            java.util.Arrays.fill(p, other);
            expect(!ScreenShareSession.asleepPicture(p), Integer.toHexString(other));
        }
        expect(!ScreenShareSession.asleepPicture(new int[0]), "nothing copied");
    }
}
