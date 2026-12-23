// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.util.HashMap;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** InputReader uses a complete line for the display ID, including any spaces in its name. */
final class DeviceRoutes {
    private static final Pattern ENTRY = Pattern.compile(
            "(?m)^[ \\t]*descriptor:[ \\t]+(\\S+)[ \\t]+uniqueId:[ \\t]+([^\\r\\n]+)");
    private static final Pattern OUR_DISPLAY = Pattern.compile(
            "virtual:com\\.android\\.shell,2000,(?:xdesx phone desktop|xdesx wireless|XdesxSplit|xdesx|Xdesx Window [^,\\s]+/[^,\\s]+),[0-9]+");
    private final Map<Integer,String> devices = new HashMap<>();

    static Map<String,String> parse(String dump) {
        Map<String,String> result = new HashMap<>();
        Matcher matches = ENTRY.matcher(dump);
        while (matches.find()) {
            String id = matches.group(2).trim();
            if (!id.isEmpty()) result.put(matches.group(1), id);
        }
        return result;
    }

    static boolean stale(String id, Set<String> live) {
        return !live.contains(id) && OUR_DISPLAY.matcher(id).matches();
    }

    void connected(int device, String descriptor) { devices.put(device, descriptor); }
    boolean connected(String descriptor) { return devices.containsValue(descriptor); }

    // Some devices expose multiple interfaces with a single association.
    String disconnected(int device) {
        String descriptor = devices.remove(device);
        return descriptor != null && !connected(descriptor) ? descriptor : null;
    }
}
