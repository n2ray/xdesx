// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.view.View;
import android.view.WindowInsets;
import android.view.Window;
import android.view.WindowManager.LayoutParams;

/** Keep the controller touchable below the IME without becoming the editor on display 0. */
final class PhoneImeFocus {
    private static final int FLAGS = LayoutParams.FLAG_NOT_FOCUSABLE | LayoutParams.FLAG_ALT_FOCUSABLE_IM;
    private boolean lent, reclaimed;

    // A shared-focus virtual editor can stop accepting focus while still visible.
    // If Android selects the controller again, it needs a real key target until
    // the editor takes over. Never interrupt a manual transfer to the phone.
    boolean topChanged(boolean top) {
        boolean next = top && (lent || reclaimed);
        if (next == reclaimed) return false;
        reclaimed = next;
        return true;
    }
    private int added;

    boolean lent() { return lent; }

    /** One explicit request. The controller never supplies an InputConnection for the app. */
    static final class Manual implements Runnable {
        private final View view;
        private final Runnable requestHost, finish;
        private boolean showing, requested, ended;

        Manual(View view, Runnable requestHost, Runnable finish) {
            this.view = view;
            this.requestHost = requestHost;
            this.finish = finish;
        }

        void start() {
            // Clear the controller's previous requested bit only while actually hidden.
            view.getWindowInsetsController().hide(WindowInsets.Type.ime());
            view.requestFocus();
            view.post(this);
            // Failure cleanup only. No polling, simulated taps or scheduled show retries.
            view.postDelayed(finish, 1200);
        }

        @Override public void run() {
            if (ended || !view.isAttachedToWindow()) return;
            if (view.hasWindowFocus()) focused();
            else requestHost.run();
        }

        void focused() {
            if (ended || showing) return;
            showing = true;
            view.post(() -> {
                if (!ended && view.hasWindowFocus() && view.isAttachedToWindow()) {
                    requested = true;
                    view.getWindowInsetsController().show(WindowInsets.Type.ime());
                }
            });
        }

        boolean requested() { return requested; }

        void visible() {
            if (!ended) view.post(finish);
        }

        void cancel() {
            ended = true;
            view.removeCallbacks(this);
            view.removeCallbacks(finish);
        }
    }

    void sync(Window window, boolean lend) {
        if (!lend) reclaimed = false;
        if (reclaimed) lend = false;
        if (lent == lend) return;
        lent = lend;
        if (lend) {
            // NOT_FOCUSABLE alone puts us over the keyboard and loses its insets.
            added = FLAGS & ~window.getAttributes().flags;
            if (added != 0) window.addFlags(added);
        } else if (added != 0) {
            window.clearFlags(added);
            added = 0;
        }
    }
}
