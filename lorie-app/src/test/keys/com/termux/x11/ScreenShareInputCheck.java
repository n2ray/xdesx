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
        input.scroll(2, 0);
        if (session.direction != 16) throw new AssertionError("scroll direction");
        input.key(42, true);
        input.releaseAll();
        expect(session, 0xffe1, -0xffe1);
        if (session.buttons != 0) throw new AssertionError("stuck button");
        new ScreenShareInput("different").tapKey(29);
        expect(session);
        System.out.println("ScreenShareInputCheck ok");
    }
}
