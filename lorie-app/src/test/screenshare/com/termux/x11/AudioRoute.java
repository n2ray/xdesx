package com.termux.x11;

/** For the checks only: the app's AudioRoute needs its resources (R). */
public final class AudioRoute {
    public static AudioRoute forScreenSharing(android.content.Context c) { return new AudioRoute(); }
    public boolean usesSystemOutput() { return true; }
    public Playback playback(android.media.AudioTrack track) { return new Playback(); }
    public static final class Playback {
        public void check(android.media.AudioTrack track, android.media.AudioDeviceInfo actual) {}
    }
}
