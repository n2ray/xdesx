// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.app.ActivityTaskManager;
import android.app.IActivityTaskManager;
import android.os.RemoteException;
import android.util.Log;
import com.android.internal.statusbar.IStatusBarService;

/** Shell only. Ask Android to retire the old display's request before changing focus. */
final class WindowImeHandoff {
    private IActivityTaskManager tasks;
    private IStatusBarService service;
    private boolean unavailable, warned;

    void hide(int display) {
        if (display <= 0 || unavailable) return;
        try {
            if (tasks == null) tasks = IActivityTaskManager.Stub.asInterface(ShellServices.get("activity_task"));
            if (service == null) service = IStatusBarService.Stub.asInterface(ShellServices.get("statusbar"));
            if (tasks == null || service == null) return;
            // A late hide can dismiss the new app's keyboard even when given the old
            // display ID. Check the system's focus, not just the X focus events.
            ActivityTaskManager.RootTaskInfo top = tasks.getFocusedRootTaskInfo();
            if (top != null && top.displayId == display) service.hideCurrentInputMethodForBubbles(display);
        } catch (LinkageError incompatible) {
            unavailable = true;
            Log.w("XdesxInjector", "Display IME handoff unavailable, using normal focus", incompatible);
        } catch (RemoteException | RuntimeException failure) {
            // Recover on the next handoff only. Never replay a hide for the previous owner.
            tasks = null;
            service = null;
            if (!warned) Log.w("XdesxInjector", "Could not hand off display IME", failure);
            warned = true;
        }
    }
}
