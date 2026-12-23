package com.termux.x11;

import com.termux.x11.screenshare.ScreenShareSession;
import java.util.Arrays;

public final class ScreenShareInputCheck {
    private static void expect(ScreenShareSession session, Integer... sequence) {
        if (!session.keys.equals(Arrays.asList(sequence))) throw new AssertionError(session.keys);
        session.keys.clear();
    }

    public static void main(String[] args) {
        ScreenShareInput input = new ScreenShareInput("target");
        ScreenShareSession session = ScreenShareSession.forHost("target");
        input.tapKey(29);
        input.tapKey(125);
        input.gestureTap(29);
        input.gestureTap(125);
        expect(session, 0xffeb, -0xffeb, 0xffe3, -0xffe3, 0xffe3, -0xffe3, 0xffeb, -0xffeb);
        input.deviceKey(1, 97, 0xffe4, true);
        input.deviceKey(2, 97, 0xffe4, true);
        input.releaseDevice(1);
        expect(session, 0xffec);
        input.deviceKey(2, 97, 0xffec, false);
        expect(session, -0xffec);
        input.deviceButton(1, 1, true);
        input.deviceButton(2, 3, true);
        input.releaseDevice(1);
        if (session.buttons != 2) throw new AssertionError("button ownership");
        // Windowed input goes through X's 120 units per notch, fullscreen goes straight to the Mac.
        DesktopInput desktop = new DesktopInput();
        LorieView x = MainActivity.getInstance("").getLorieView();
        for (int[] axis : new int[][] {{1,0,16}, {-1,0,8}, {0,1,64}, {0,-1,32}}) {
            int dy = axis[0], dx = axis[1], bit = axis[2];
            desktop.scroll(dy, dx);
            if (x.wheelY != 120 * dy || x.wheelX != 120 * dx) throw new AssertionError("X wheel");
            input.scrollAt(.5f, .5f, x.wheelY / 120, x.wheelX / 120);
            if (session.direction != bit || session.points != 36) throw new AssertionError("window wheel");
            desktop.scrollFine(dy * .25f, dx * .25f, 0);
            if (x.wheelY != 30 * dy || x.wheelX != 30 * dx) throw new AssertionError("X fine wheel");
            input.scrollFine(dy * .25f, dx * .25f, 0);
            if (session.direction != bit || session.points != 9) throw new AssertionError("Mac fine wheel");
            input.scroll(dy, dx);
            if (session.direction != bit || session.points != 36) throw new AssertionError("Mac wheel");
        }
        input.key(42, true);
        input.releaseAll();
        expect(session, 0xffe1, -0xffe1);
        if (session.buttons != 0) throw new AssertionError("stuck button");
        new ScreenShareInput("different").tapKey(29);
        expect(session);
        System.out.println("ScreenShareInputCheck ok");
    }
}
