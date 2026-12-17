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
