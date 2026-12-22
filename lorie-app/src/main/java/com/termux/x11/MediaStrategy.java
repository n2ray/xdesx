package com.termux.x11;

import java.lang.reflect.Method;
import java.util.List;

/** Media policy lookup shared by output selection and cleanup, including first attach. */
final class MediaStrategy {
    private MediaStrategy() {}

    static <T> T resolve(Class<?> manager, Class<T> strategy, Object media, int music)
            throws ReflectiveOperationException {
        // Android 17 on the 15 Ultra exposes the list on AudioManager only.
        // Some earlier frameworks expose it on AudioProductStrategy instead.
        List<?> all = null;
        try {
            all = (List<?>) manager.getMethod("getAudioProductStrategies").invoke(null);
        } catch (ReflectiveOperationException | RuntimeException ignored) { }
        if (all == null || all.isEmpty()) {
            all = (List<?>) strategy.getMethod("getAudioProductStrategies").invoke(null);
        }
        if (all == null || all.isEmpty()) throw new IllegalStateException("No audio strategies");
        Method id = strategy.getMethod("getId");
        try {
            Method supports = strategy.getMethod("supportsAudioAttributes", media.getClass());
            for (Object s : all) {
                try {
                    if (Boolean.TRUE.equals(supports.invoke(s, media))) {
                        int value = (Integer) id.invoke(s);
                        if (value >= 0) return strategy.cast(s);
                    }
                } catch (ReflectiveOperationException | RuntimeException ignored) {
                    // A vendor strategy may reject the query. Keep checking the rest.
                }
            }
        } catch (NoSuchMethodException ignored) { }
        Method legacy = strategy.getMethod("getAudioAttributesForLegacyStreamType", int.class);
        for (Object s : all) {
            try {
                if (legacy.invoke(s, music) != null) {
                    int value = (Integer) id.invoke(s);
                    if (value >= 0) return strategy.cast(s);
                }
            } catch (ReflectiveOperationException | RuntimeException ignored) { }
        }
        throw new IllegalStateException("Media strategy unavailable");
    }
}
