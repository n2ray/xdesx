// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

public final class InjectorCallerCheck {
    public static void main(String[] args) {
        int[] queries = {0};
        InjectorCaller caller = new InjectorCaller("xdesx", uid -> {
            if (++queries[0] == 1) return null;
            if (uid == 10234) return new String[]{"shared", "xdesx"};
            if (uid == 110234) return new String[]{"unrelated"};
            return new String[0];
        });
        if (caller.accepts(-1) || caller.accepts(10234) || caller.accepts(0))
            throw new AssertionError("unverified caller");
        if (!caller.accepts(10234)) throw new AssertionError("retry with shared UID");
        if (caller.accepts(110234)) throw new AssertionError("other profile");
        for (int i = 0; i < 1000; i++)
            if (!caller.accepts(10234)) throw new AssertionError("verified client");
        if (queries[0] != 4) throw new AssertionError("unexpected package queries: " + queries[0]);
        if (new InjectorCaller("xdesx", uid -> null).accepts(10234))
            throw new AssertionError("trust leaked between service instances");
    }
}
