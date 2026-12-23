package io.github.n2ray.xdesx.input;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;
import java.util.function.Consumer;
import org.junit.Test;

/** Replay the same stroke through the phone pad, receiver and Mac picture, including after lift. */
public class ScrollDirectionTest {
    @Test public void fingerDirectionAndMomentum() {
        for (boolean natural : new boolean[] {false, true}) {
            for (int[] axis : new int[][] {{0,1}, {0,-1}, {1,0}, {-1,0}}) {
                for (String mode : new String[] {"phone", "receiverPad", "receiverPicture", "macPicture"})
                    stroke(mode, natural, axis[0], axis[1]);
            }
        }
    }

    private void stroke(String mode, boolean natural, int dx, int dy) {
        Tuning t = new Tuning();
        t.desktopPad = mode.equals("phone");
        t.naturalScroll = natural;
        FakeScheduler clock = new FakeScheduler();
        Recorder rec = new Recorder();
        Consumer<Touches> send;
        if (mode.equals("macPicture")) {
            PictureTouch picture = new PictureTouch(t, clock, new PictureTouch.Sink() {
                public void position(float x, float y) {}
                public void button(int button, boolean down) {}
                public void scroll(float y, float x) { rec.scroll(Input.CHANGE, x, y); }
            });
            picture.bounds(800, 800);
            send = picture::onTouch;
        } else if (mode.equals("receiverPicture")) {
            send = new DirectTouch(t, clock, rec)::onTouch;
        } else {
            send = new Touchpad(t, clock, rec)::onTouch;
        }
        Touches e = new Touches();
        send.accept(e.set(Touches.DOWN, 0, 0).pointer(0, 300, 300));
        clock.advance(10);
        send.accept(e.set(Touches.POINTER_DOWN, 1, 10).pointer(0, 300, 300).pointer(1, 380, 300));
        for (int i = 1; i <= 8; i++) {
            clock.advance(10 + 10*i);
            int x = 300 + 14*i*dx, y = 300 + 14*i*dy;
            send.accept(e.set(Touches.MOVE, 0, clock.now()).pointer(0, x, y).pointer(1, x+80, y));
        }
        int sign = natural ? -1 : 1;
        float moved = sign * (dx*rec.scrollX + dy*rec.scrollY);
        String label = mode + " natural=" + natural + " axis=" + dx + "," + dy;
        assertTrue(label, moved > 0);
        int x = 300 + 112*dx, y = 300 + 112*dy;
        clock.advance(100);
        send.accept(e.set(Touches.POINTER_UP, 1, 100).pointer(0, x, y).pointer(1, x+80, y));
        clock.advance(110);
        send.accept(e.set(Touches.UP, 0, 110).pointer(0, x, y));
        clock.advance(300);
        assertTrue(label + " coast", sign * (dx*rec.scrollX + dy*rec.scrollY) > moved);
        assertEquals(label, 0f, dx*rec.scrollY + dy*rec.scrollX, 0f);
    }
}
