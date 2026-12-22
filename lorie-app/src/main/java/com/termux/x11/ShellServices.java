package com.termux.x11;

import android.os.IBinder;
import android.os.ServiceManager;

/** Shell only. Ask the platform each time so crashed services can be reacquired. */
final class ShellServices {
    private ShellServices() {}

    static IBinder get(String name) {
        try {
            return ServiceManager.getService(name);
        } catch (LinkageError incompatible) {
            throw new IllegalStateException("Platform service lookup unavailable: " + name, incompatible);
        }
    }
}
