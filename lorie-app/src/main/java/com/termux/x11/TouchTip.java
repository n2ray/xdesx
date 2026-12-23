// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.PorterDuff;
import android.graphics.Rect;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;

/** Local finger indicator. Moving a normal child view submits a new
 * controller frame on every swipe. Instead move one pre-painted buffer.
 * Use the view itself only if the device won't give us a child layer. */
final class TouchTip extends View implements SurfaceHolder.Callback {
    final int size;
    private SurfaceView screen;
    private final Paint ink=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final CursorPosition position=new CursorPosition();
    private final Rect source=new Rect(), destination=new Rect();
    private SurfaceControl layer;
    private SurfaceControl.Transaction transaction;
    private boolean fallback, visible;
    private int lastX, lastY, lastSize;

    public TouchTip(android.content.Context context) {
        super(context);
        size=(int)Math.ceil(12*getResources().getDisplayMetrics().density);
        source.set(0,0,size,size);
        setVisibility(INVISIBLE);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    void attach(SurfaceView screen) {
        this.screen=screen;
        screen.getHolder().addCallback(this);
    }

    void detach() {
        hideTip();
        screen.getHolder().removeCallback(this);
        drop();
        screen=null;
    }

    @Override protected void onDraw(Canvas c) { drawTip(c); }

    private void drawTip(Canvas c) {
        float r=size/2f;
        ink.setColor(0xe6ffffff);
        c.drawCircle(r,r,r,ink);
        ink.setColor(0xd9006aff);
        c.drawCircle(r,r,.75f*r,ink);
    }

    private void createLayer() {
        SurfaceControl parent=screen.getSurfaceControl();
        if (parent==null || !parent.isValid()) throw new IllegalStateException("No phone surface");
        transaction=new SurfaceControl.Transaction();
        layer=new SurfaceControl.Builder().setName("xdesx touch tip").setParent(parent)
                .setBufferSize(size,size).setFormat(PixelFormat.RGBA_8888).setOpaque(false).build();
        Surface surface=new Surface(layer);
        try {
            Canvas c=surface.lockCanvas(null);
            try {
                c.drawColor(Color.TRANSPARENT,PorterDuff.Mode.CLEAR);
                drawTip(c);
            } finally { surface.unlockCanvasAndPost(c); }
        } finally { surface.release(); }
        transaction.setLayer(layer,Integer.MAX_VALUE);
    }

    void place(float x,float y,float left,float top,float zoom) {
        if (!fallback) try {
            if (layer==null) createLayer();
            int side=Math.max(1,Math.round(size/zoom));
            int px=Math.round((x-left)/zoom-side*.5f), py=Math.round((y-top)/zoom-side*.5f);
            if (visible && px==lastX && py==lastY && side==lastSize) return;
            if (side==size && (lastSize==0 || lastSize==size)) {
                position.move(transaction,layer,px,py,size,size);
            } else {
                // Undo the parent's zoom, including the first frame back at 1:1.
                destination.set(px,py,px+side,py+side);
                transaction.setGeometry(layer,source,destination,Surface.ROTATION_0);
            }
            if (!visible) transaction.setVisibility(layer,true);
            transaction.apply();
            lastX=px; lastY=py; lastSize=side;
            visible=true;
            return;
        } catch (RuntimeException e) {
            drop();
            fallback=true;
        }
        setX(x-size*.5f);
        setY(y-size*.5f);
        setVisibility(VISIBLE);
    }

    void hideTip() {
        if (fallback) setVisibility(INVISIBLE);
        if (!visible) return;
        visible=false;
        try { transaction.setVisibility(layer,false).apply(); }
        catch (RuntimeException e) { drop(); }
    }

    private void drop() {
        visible=false;
        lastSize=0;
        if (layer!=null) {
            try { if (layer.isValid()) transaction.reparent(layer,null).apply(); }
            catch (RuntimeException ignored) { /* Parent was already removed. */ }
            layer.release();
            layer=null;
        }
        if (transaction!=null) transaction.close();
        transaction=null;
    }

    @Override public void surfaceCreated(SurfaceHolder holder) { fallback=false; }
    @Override public void surfaceChanged(SurfaceHolder holder,int format,int width,int height) { }
    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        setVisibility(INVISIBLE);
        drop();
    }
}
