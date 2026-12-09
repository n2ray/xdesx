package com.termux.x11;

/** For the checks only: the app's ShareHub owns the phone's clipboard and its threads. */
public final class ShareHub {
    public interface Endpoint {
        boolean clipboard(String text);
    }

    private static final ShareHub INSTANCE = new ShareHub();

    public static ShareHub get(android.content.Context c) { return INSTANCE; }

    public boolean on() { return false; }

    public void joinScreen(Endpoint e, String key) { }

    public void put(String text, Endpoint from) { }

    public void leave(Endpoint e) { }
}
