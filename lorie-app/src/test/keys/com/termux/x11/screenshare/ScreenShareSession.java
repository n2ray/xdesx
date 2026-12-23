package com.termux.x11.screenshare;

import java.util.ArrayList;
import java.util.List;

/** Capture what the production input adapter sends, without a network or a Mac. */
public final class ScreenShareSession {
    public static final String TAG = "test";
    private static final ScreenShareSession active = new ScreenShareSession();
    public static ScreenShareSession forHost(String id) { return active; }
    public final ScreenShareSession host = this, sizing = this;
    public final String id = "target";
    public final int width = 1280, height = 720, screenW = width, screenH = height;
    public int pictureW() { return width; }
    public int pictureH() { return height; }
    public final List<Integer> keys = new ArrayList<>();
    public int buttons, direction, points;
    public void key(boolean down, int key) { keys.add(down ? key : -key); }
    public void pointer(int mask, int x, int y) { buttons = mask; }
    public void wheel(int mask, int bit, int x, int y, int count) { direction = bit; points = count; }
}
