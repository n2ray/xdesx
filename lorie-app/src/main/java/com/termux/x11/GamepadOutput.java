// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.view.MotionEvent;
import java.util.Arrays;

/** Fold all held controls into one report. Releasing one chord must not release a shared modifier. */
final class GamepadOutput {
    interface Sink {
        void key(int scan, boolean down);
        void button(int button, boolean down);
        void move(int dx, int dy);
        void touches(int action, int[] ids, float[] x, float[] y);
    }

    private final Sink sink;
    private static final int CAPACITY=GamepadLayout.N;
    private final int[] held=new int[CAPACITY*4], next=new int[CAPACITY*4], ids=new int[CAPACITY];
    private final float[] xs=new float[CAPACITY], ys=new float[CAPACITY];
    private int count, wanted, fingers, active;
    private float restX, restY;
    private boolean moved;

    GamepadOutput(Sink sink) { this.sink=sink; }

    void press(int code) {
        if (index(next,wanted,code)<0) next[wanted++]=code;
    }

    void direction(GamepadBinding binding, int hat) {
        if (hat==GamepadHid.HAT_NONE) return;
        press(binding.scans[hat/2]);
        if ((hat&1)!=0) press(binding.scans[(hat/2+1)%4]);
    }

    void look(float dx, float dy) {
        restX+=dx;
        restY+=dy;
        int x=Math.round(restX), y=Math.round(restY);
        if (x==0 && y==0) return;
        restX-=x;
        restY-=y;
        sink.move(x,y);
    }

    void touch(int id,GamepadBinding binding,float dx,float dy) {
        active |= 1<<id;
        int at=index(ids,fingers,id);
        boolean added=at<0;
        if (added) {
            at=fingers++;
            ids[at]=id;
        }
        float x=GamepadLayout.clamp(binding.x + dx*binding.radius/binding.aspect,0,1);
        float y=GamepadLayout.clamp(binding.y + dy*binding.radius,0,1);
        moved |= !added && (xs[at]!=x || ys[at]!=y);
        xs[at]=x;
        ys[at]=y;
        if (added) frame(at==0 ? MotionEvent.ACTION_DOWN :
                MotionEvent.ACTION_POINTER_DOWN | (at<<MotionEvent.ACTION_POINTER_INDEX_SHIFT));
    }

    private static int index(int[] a,int n,int value) {
        for (int i=0;i<n;i++) if (a[i]==value) return i;
        return -1;
    }

    private void frame(int action) {
        // The injector can enqueue these arrays, so the next frame must not mutate them.
        sink.touches(action,Arrays.copyOf(ids,fingers),Arrays.copyOf(xs,fingers),Arrays.copyOf(ys,fingers));
        moved=false;
    }

    private void send(int code,boolean down) {
        if (code<0) sink.button(-code,down);
        else sink.key(code,down);
    }

    void flush() {
        for (int i=count-1;i>=0;i--) if (index(next,wanted,held[i])<0) send(held[i],false);
        for (int i=0;i<wanted;i++) if (index(held,count,next[i])<0) send(next[i],true);
        System.arraycopy(next,0,held,0,wanted);
        count=wanted;
        wanted=0;
        for (int i=fingers-1;i>=0;i--) {
            if ((active & (1<<ids[i]))!=0) continue;
            frame(fingers==1 ? MotionEvent.ACTION_UP :
                    MotionEvent.ACTION_POINTER_UP | (i<<MotionEvent.ACTION_POINTER_INDEX_SHIFT));
            int n=--fingers-i;
            System.arraycopy(ids,i+1,ids,i,n);
            System.arraycopy(xs,i+1,xs,i,n);
            System.arraycopy(ys,i+1,ys,i,n);
        }
        if (moved && fingers>0) frame(MotionEvent.ACTION_MOVE);
        active=0;
    }

    void release() {
        if (fingers>0) frame(MotionEvent.ACTION_CANCEL);
        fingers=active=wanted=0;
        restX=restY=0;
        flush();
    }
}
