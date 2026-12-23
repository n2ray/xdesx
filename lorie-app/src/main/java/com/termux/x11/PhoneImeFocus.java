// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.view.Window;
import android.view.WindowManager.LayoutParams;

/** Keep the controller touchable below the IME without becoming the editor on display 0. */
final class PhoneImeFocus {
    private static final int FLAGS = LayoutParams.FLAG_NOT_FOCUSABLE | LayoutParams.FLAG_ALT_FOCUSABLE_IM;
    private boolean lent;
    private int added;

    boolean lent() { return lent; }

    void sync(Window window, boolean lend) {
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
