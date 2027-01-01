// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Rect;
import android.os.RemoteException;
import android.util.Log;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.Toast;
import com.termux.x11.app.R;

/** A single input owner. Release against the old destination before changing displays or windows. */
final class GameControls implements GamepadView.Host {
    private final FrameLayout root;
    private final DesktopInput desktop;
    private final Runnable changed, openCapture;
    private final Rect content = new Rect();
    private final View.OnLayoutChangeListener resize = (v,l,t,r,b,ol,ot,or,ob) -> fit();
    private GamepadView view;
    private View anchor;
    private IInjector service;
    private int display, width, height;
    private XdesxWindow window;
    private boolean custom, phone, touching, warned;
    private String app;

    GameControls(FrameLayout root, DesktopInput desktop, Runnable changed, Runnable openCapture) {
        this.root = root;
        this.desktop = desktop;
        this.changed = changed;
        this.openCapture = openCapture;
    }

    boolean active() { return anchor != null; }
    @Override public boolean nativePad() { return active() && window != null; }
    boolean mappedTouch() { return touching; }

    void open(View area, boolean overlay, boolean keys, IInjector injector, int output,
              XdesxWindow target, String appKey, int w, int h) {
        if (active()) {
            view.hide();
            anchor.removeOnLayoutChangeListener(resize);
        }
        if (view == null) {
            view = new GamepadView(root.getContext(), this);
            // The sleeping phone's black cover stays above the controls.
            root.addView(view, root.indexOfChild((View) area.getParent()) + 1, new FrameLayout.LayoutParams(-1,-1));
        }
        anchor = area;
        anchor.addOnLayoutChangeListener(resize);
        service = injector;
        display = output;
        window = target;
        phone = overlay;
        custom = keys;
        warned = false;
        view.setVisibility(View.VISIBLE);
        fit();
        configure(appKey,w,h);
        changed.run();
        refocus();
    }

    private void fit() {
        if (!active()) return;
        FrameLayout.LayoutParams p = (FrameLayout.LayoutParams)view.getLayoutParams();
        p.leftMargin = anchor.getLeft();
        p.topMargin = anchor.getTop();
        p.width = anchor.getWidth();
        p.height = anchor.getHeight();
        view.setLayoutParams(p);
    }

    void sync(IInjector injector, int output, XdesxWindow target, String appKey, int w, int h) {
        if (!active()) return;
        if (service != injector || display != output || window != target || w <= 0 || h <= 0) {
            exit();
        } else if (width != w || height != h || !app.equals(appKey)) {
            release();
            configure(appKey,w,h);
        }
    }

    private void configure(String key, int w, int h) {
        app = key;
        width = w;
        height = h;
        content.set(0,0,w,h);
        if (window != null) {
            try {
                Rect bounds = service.xdesxPortraitBounds(display, key.split("@",2)[0]);
                if (bounds != null && !bounds.isEmpty() && content.contains(bounds)) content.set(bounds);
                if (!custom) service.gamepadOpen();
            } catch (RemoteException e) { failed(e); }
        }
        view.show(app,phone || custom,custom,(float) content.width()/content.height());
    }

    void refocus() {
        if (nativePad()) try { service.focusDisplay(display); }
        catch (RemoteException e) { failed(e); }
    }

    void release() {
        if (!active()) return;
        view.releaseAll();
        if (touching) touches(MotionEvent.ACTION_CANCEL,new int[0],new float[0],new float[0]);
    }

    void back() { if (active() && !view.back()) exit(); }

    @Override public void exit() {
        if (!active()) return;
        view.hide(); // Release while the old destination is still bound.
        anchor.removeOnLayoutChangeListener(resize);
        anchor = null;
        view.setVisibility(View.GONE);
        service = null;
        window = null;
        changed.run();
    }

    @Override public void capture() {
        release();
        openCapture.run();
    }

    @Override public void state(int buttons,int hat,int lx,int ly,int rx,int ry,int lt,int rt) {
        if (!nativePad()) return;
        try { service.gamepad(buttons,hat,lx,ly,rx,ry,lt,rt); }
        catch (RemoteException e) { failed(e); }
    }

    @Override public void end() {
        if (nativePad()) try { service.gamepadEnd(); }
        catch (RemoteException e) { failed(e); }
    }

    @Override public void key(int scan,boolean down) {
        if (!active()) return;
        if (window == null) desktop.key(scan,down);
        else nativeInput(4,scan,down ? 1 : 0);
    }

    @Override public void button(int button,boolean down) {
        if (!active()) return;
        if (window == null) desktop.button(button,down);
        else nativeInput(2,button,down ? 1 : 0);
    }

    @Override public void move(int dx,int dy) {
        if (!active()) return;
        if (window == null) desktop.move(dx,dy);
        else nativeInput(1,dx,dy);
    }

    private void nativeInput(int op,float x,float y) {
        try { service.xdesxNativeInput(op,x,y); }
        catch (RemoteException e) { failed(e); }
    }

    @Override public void touches(int action,int[] ids,float[] x,float[] y) {
        if (!nativePad()) return;
        for (int i=0;i<ids.length;i++) {
            x[i] = content.left + x[i]*(content.width()-1);
            y[i] = content.top + y[i]*(content.height()-1);
        }
        try {
            service.screenTouch(action,ids,x,y);
            touching = action != MotionEvent.ACTION_UP && action != MotionEvent.ACTION_CANCEL;
        } catch (RemoteException e) { touching = false; failed(e); }
    }

    private void failed(RemoteException e) {
        if (warned) return;
        warned = true;
        Log.w("Xdesx","game controls disconnected",e);
        Toast.makeText(root.getContext(),R.string.xu_window_input_unavailable,Toast.LENGTH_SHORT).show();
    }
}
