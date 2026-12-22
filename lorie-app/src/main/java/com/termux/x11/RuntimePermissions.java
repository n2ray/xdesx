package com.termux.x11;

import java.util.LinkedHashMap;
import java.util.function.BiConsumer;

/** Activity permits only one permission dialog at a time. The first entry owns it until the callback. */
final class RuntimePermissions {
    private final LinkedHashMap<Integer, String[]> requests = new LinkedHashMap<>();
    private final BiConsumer<String[], Integer> launch;

    RuntimePermissions(BiConsumer<String[], Integer> launch) {
        this.launch = launch;
    }

    // A Mac launch and wireless discovery can overlap. Keep one continuation per
    // operation and never replay a denied operation on a later grant.
    private final LinkedHashMap<String, Runnable> networkActions = new LinkedHashMap<>();

    void network(String id, Runnable action, int code, String permission) {
        networkActions.putIfAbsent(id, action);
        request(code, permission);
    }

    void networkResult(boolean granted) {
        Runnable[] actions = networkActions.values().toArray(new Runnable[0]);
        networkActions.clear();
        if (granted) for (Runnable action : actions) action.run();
    }

    boolean busy() { return !requests.isEmpty(); }

    void request(int code, String... permissions) {
        if (requests.putIfAbsent(code, permissions) == null && requests.size() == 1)
            launch.accept(permissions, code);
    }

    void answered(int code) {
        if (!busy() || requests.keySet().iterator().next() != code) return;
        requests.remove(code);
        if (busy()) {
            int next = requests.keySet().iterator().next();
            launch.accept(requests.get(next), next);
        }
    }
}
