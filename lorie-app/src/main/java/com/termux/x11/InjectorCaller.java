// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

/** Cache only a verified full UID for this service instance. A failed lookup can be retried. */
final class InjectorCaller {
    interface Lookup { String[] packagesForUid(int uid); }

    private final String app;
    private final Lookup lookup;
    private volatile int verified = -1;

    InjectorCaller(String app, Lookup lookup) {
        this.app = app;
        this.lookup = lookup;
    }

    boolean accepts(int uid) {
        if (uid < 0) return false;
        if (uid == verified) return true;
        String[] packages = lookup.packagesForUid(uid);
        if (packages == null) return false;
        for (String name : packages) {
            if (app.equals(name)) {
                verified = uid;
                return true;
            }
        }
        return false;
    }
}
