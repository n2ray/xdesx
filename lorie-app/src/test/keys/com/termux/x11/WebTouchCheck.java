package com.termux.x11;

import android.os.Handler;
import io.github.n2ray.xdesx.input.GestureOutput;
import io.github.n2ray.xdesx.input.Tuning;
import java.util.ArrayList;
import java.util.List;

/** Fingers on a browser's page: on the picture, as a touchpad, and what is still held when the page goes away. */
public final class WebTouchCheck {
    private static final int DOWN = 0, UP = 1, MOVE = 2, SECOND_DOWN = 5 | 1 << 8, SECOND_UP = 6 | 1 << 8;
    private static final List<String> sent = new ArrayList<>();
    private static final Tuning like = new Tuning();
    private static int moves, scrolls;

    private static void expect(Object actual, Object wanted) {
        if (!wanted.equals(actual)) throw new AssertionError("got " + actual + ", not " + wanted);
    }

    /** One finger, or two side by side. */
    private static void touch(WebTouch web, int action, int fingers, float x, float y) {
        int[] ids = new int[fingers];
        float[] xs = new float[fingers], ys = new float[fingers];
        for (int i = 0; i < fingers; i++) { ids[i] = i; xs[i] = x + 100 * i; ys[i] = y; }
        web.touch(action, ids, xs, ys, 2, like);
        Handler.advance(10);
    }

    private static List<String> taken() {
        List<String> was = new ArrayList<>(sent);
        sent.clear();
        Handler.advance(1000);
        sent.clear();
        return was;
    }

    public static void main(String[] args) {
        WebTouch web = new WebTouch(new GestureOutput() {
            @Override public void move(int dx, int dy) { moves += dx; }
            @Override public void button(int button, boolean down) { sent.add((down ? "+" : "-") + button); }
        }, (action, x, y) -> sent.add(action + "@" + (int) x + "," + (int) y), new PhoneDesktopViewport.Scroll() {
            @Override public boolean begin(float x, float y) { return true; }
            @Override public void move(float dx, float dy) { scrolls++; }
            @Override public void end() { sent.add("scrolled"); }
        }, new PhoneDesktopViewport.DesktopActions() {
            @Override public boolean available() { return true; }
            @Override public void contextClick(float x, float y) { sent.add("context@" + (int) x + "," + (int) y); }
            @Override public void cycle(int direction) { }
            @Override public void finishCycle(boolean cancel) { }
        });

        // On the picture: a tap clicks where it is
        touch(web, DOWN, 1, 300, 200);
        touch(web, UP, 1, 300, 200);
        Handler.advance(400);
        expect(taken(), List.of("0@300,200", "1@300,200"));

        // A finger that rests is the right click, when it lifts
        touch(web, DOWN, 1, 300, 200);
        Handler.advance(700);
        touch(web, UP, 1, 300, 200);
        expect(taken(), List.of("context@300,200"));

        // Rest, then drag; the page goes away: the button comes up
        touch(web, DOWN, 1, 300, 200);
        Handler.advance(700);
        touch(web, MOVE, 1, 400, 200);
        web.cancel();
        List<String> drag = taken();
        expect(drag.get(0), "0@300,200");
        expect(drag.get(drag.size() - 1).startsWith("3@"), true);

        // A finger that moves at once scrolls and presses nothing
        touch(web, DOWN, 1, 300, 200);
        for (int i = 1; i <= 8; i++) touch(web, MOVE, 1, 300, 200 + 20 * i);
        touch(web, UP, 1, 300, 360);
        Handler.advance(3000);
        expect(taken(), List.of("scrolled"));
        expect(scrolls > 0, true);

        // As a touchpad the same finger moves the pointer, and two that tap are the right button
        web.onPicture(false);
        expect(web.onPicture(), false);
        touch(web, DOWN, 1, 300, 200);
        for (int i = 1; i <= 8; i++) touch(web, MOVE, 1, 300 + 20 * i, 200);
        touch(web, UP, 1, 460, 200);
        expect(taken(), List.of());
        expect(moves > 0, true);
        touch(web, DOWN, 1, 300, 200);
        touch(web, SECOND_DOWN, 2, 300, 200);
        touch(web, SECOND_UP, 2, 300, 200);
        touch(web, UP, 1, 300, 200);
        Handler.advance(400);
        List<String> right = taken();
        expect(right.size(), 2);
        expect(right.get(0).startsWith("+") && right.get(1).equals("-" + right.get(0).substring(1)), true);
        System.out.println("WebTouch: browser touches passed");
    }
}
