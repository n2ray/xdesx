package com.termux.x11;

import java.util.List;

public final class MediaStrategyCheck {
    private static final int MUSIC = 3;
    private static final Object MEDIA = new Object();

    public static class Strategy {
        final int id;
        Strategy(int id) { this.id = id; }
        public int getId() { return id; }
        public boolean supportsAudioAttributes(Object usage) { return usage == MEDIA && id == 0; }
        public Object getAudioAttributesForLegacyStreamType(int stream) {
            return stream == MUSIC && id == 91 ? MEDIA : null;
        }
    }

    // No static getter on Strategy. This was the startup failure on the 15 Ultra.
    public static class Manager {
        public static List<Strategy> getAudioProductStrategies() {
            return List.of(new Strategy(5), new Strategy(0));
        }
    }

    public static class OldStrategy extends Strategy {
        OldStrategy() { super(91); }
        public static List<Strategy> getAudioProductStrategies() { return List.of(new OldStrategy()); }
    }

    public static class Empty {
        public static List<Strategy> getAudioProductStrategies() { return List.of(); }
    }

    public static class Mixed {
        public static List<Strategy> getAudioProductStrategies() {
            return List.of(new Strategy(5) {
                @Override public boolean supportsAudioAttributes(Object usage) { throw new UnsupportedOperationException(); }
            }, new Strategy(0));
        }
    }

    public static class Unmatched {
        public static List<Strategy> getAudioProductStrategies() { return List.of(new Strategy(5)); }
    }

    public static void main(String[] args) throws Exception {
        if (MediaStrategy.resolve(Manager.class, Strategy.class, MEDIA, MUSIC).getId() != 0)
            throw new AssertionError("manager-only lookup must accept strategy zero");
        if (MediaStrategy.resolve(Object.class, OldStrategy.class, MEDIA, MUSIC).getId() != 91)
            throw new AssertionError("legacy music strategy");
        if (MediaStrategy.resolve(Empty.class, OldStrategy.class, MEDIA, MUSIC).getId() != 91)
            throw new AssertionError("empty manager result must try the legacy getter");
        if (MediaStrategy.resolve(Mixed.class, Strategy.class, MEDIA, MUSIC).getId() != 0)
            throw new AssertionError("a broken vendor entry must not hide a later match");
        try {
            MediaStrategy.resolve(Unmatched.class, Strategy.class, MEDIA, MUSIC);
            throw new AssertionError("must not guess strategy 5");
        } catch (IllegalStateException expected) { }
    }
}
