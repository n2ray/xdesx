package com.termux.x11;

import android.app.Activity;
import android.app.ActivityOptions;
import android.content.Intent;
import android.graphics.Rect;
import android.os.Bundle;
import android.view.Display;
import android.view.SurfaceHolder;
import android.view.WindowInsets;
import android.view.WindowInsetsController;

/** A parked car hosts a surface of the existing X desktop. Android Auto owns its lifecycle. */
public final class XdesxCarActivity extends Activity implements SurfaceHolder.Callback {
    PhoneDesktopViewport viewport;
    private android.view.SurfaceView screen;
    private boolean resumed;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        viewport = new PhoneDesktopViewport(this);
        screen = viewport.screen;
        screen.getHolder().addCallback(this);
        getWindow().setDecorFitsSystemWindows(false);
        setContentView(CarTouchSurface.inSafeArea(viewport));
    }

    @Override protected void onResume() {
        super.onResume();
        if (getDisplay() == null || getDisplay().getDisplayId() == Display.DEFAULT_DISPLAY) {
            finish();
            return;
        }
        requestImmersiveMode();
        resumed = true;
        publish();
        if (((XdesxApp)getApplication()).desktopController == null) {
            ActivityOptions options = ActivityOptions.makeBasic();
            options.setLaunchDisplayId(Display.DEFAULT_DISPLAY);
            startActivity(new Intent(this, XdesxActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), options.toBundle());
        }
    }

    // Ask once per entry. The host can keep its controls visible, and the user
    // can reveal them by swiping. Only actual insets determine the desktop size.
    private void requestImmersiveMode() {
        WindowInsetsController controller = getWindow().getInsetsController();
        if (controller == null) return;
        try {
            controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
        } catch (SecurityException denied) {
            android.util.Log.i("Xdesx", "Car host requires visible system bars");
        }
    }

    private void publish() {
        if (!resumed || !screen.getHolder().getSurface().isValid()) return;
        Rect frame = screen.getHolder().getSurfaceFrame();
        if (frame.isEmpty()) return;
        android.util.Log.i("Xdesx","car surface "+frame.width()+"x"+frame.height()
                +" at "+viewport.getLeft()+","+viewport.getTop());
        ((XdesxApp)getApplication()).carOutput(this, screen.getHolder().getSurface(), frame.width(), frame.height());
    }

    @Override protected void onPause() {
        resumed = false;
        detachOutput();
        super.onPause();
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {}
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) { publish(); }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { detachOutput(); }

    private void detachOutput() {
        // The controller can be between service connections and unable to process a surface update.
        viewport.unbind();
        ((XdesxApp)getApplication()).carOutput(this, null, 0, 0);
    }
}
