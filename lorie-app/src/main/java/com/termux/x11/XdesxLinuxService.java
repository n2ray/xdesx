package com.termux.x11;

import android.content.Context;
import android.content.Intent;
import android.util.Log;

/** Own the notification for the apps-only guest independently of the SSH service. */
public final class XdesxLinuxService extends LinuxService {
    private static Process owner;

    @Override protected boolean appSession() { return true; }

    /** The microphone or camera was just allowed, with the app in front: the running service takes its type (LinuxService). */
    static synchronized void permissionAllowed(Context context) {
        if (owner == null) return;
        try {
            context.startForegroundService(new Intent(context, XdesxLinuxService.class));
        } catch (RuntimeException e) {
            Log.w("XDesX", "Ubuntu session notification unavailable", e);
        }
    }

    static synchronized void started(Context context, Process guest) {
        try {
            context.startForegroundService(new Intent(context, XdesxLinuxService.class));
        } catch (RuntimeException e) {
            Log.w("XDesX", "Ubuntu session notification unavailable", e);
            return;
        }
        owner = guest;
        new Thread(() -> {
            try {
                guest.waitFor();
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return;
            }
            synchronized (XdesxLinuxService.class) {
                if (owner == guest) {
                    owner = null;
                    context.stopService(new Intent(context, XdesxLinuxService.class));
                }
            }
        }, "xdesx-guest-exit").start();
    }
}
