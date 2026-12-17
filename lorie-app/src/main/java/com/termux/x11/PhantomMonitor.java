package com.termux.x11;

/** Recognize both Android boolean strings and numeric ROM flags.
 * Unset or unrecognized values defer to the device's child-process limit. */
final class PhantomMonitor {
    private PhantomMonitor() {}
    static Boolean read(String raw) {
        if (raw == null) return null;
        String value = raw.trim();
        if ("1".equals(value) || "true".equalsIgnoreCase(value)) return true;
        if ("0".equals(value) || "false".equalsIgnoreCase(value)) return false;
        return null;
    }
}
