package com.termux.x11;

import android.app.Activity;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;

/** Keep the desktop's back action local to its window, behind dialogs and the IME. */
abstract class DesktopBackActivity extends Activity {
    protected abstract void desktopBack();

    // The shared-UID build deliberately retains its legacy target and key dispatch.
    private boolean usesBackDispatcher() {
        return Build.VERSION.SDK_INT >= 33 && getApplicationInfo().targetSdkVersion >= 33;
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (Build.VERSION.SDK_INT >= 33 && usesBackDispatcher()) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::desktopBack);
        }
    }

    @Override public boolean onKeyUp(int code, KeyEvent event) {
        if (code == KeyEvent.KEYCODE_BACK && !usesBackDispatcher() && event.isTracking() && !event.isCanceled()) {
            desktopBack();
            return true;
        }
        return super.onKeyUp(code, event);
    }
}
