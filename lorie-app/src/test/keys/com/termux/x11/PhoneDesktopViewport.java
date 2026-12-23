package com.termux.x11;

/** Where a browser's touches go on the phone's desktop. */
final class PhoneDesktopViewport {
    interface Touch { void send(int action, float x, float y); }
    interface Scroll {
        boolean begin(float x, float y);
        void move(float dx, float dy);
        default void end() { }
    }
    interface DesktopActions {
        boolean available();
        boolean fingerDown(float x,float y,float pixelsPerDp);
        int fingerTarget();
        boolean fingerPress(boolean drag,float x,float y);
        void fingerEnd();
        default boolean canCycle() { return available(); }
        void contextClick(float x, float y);
        void cycle(int direction);
        void finishCycle(boolean cancel);
    }
}
