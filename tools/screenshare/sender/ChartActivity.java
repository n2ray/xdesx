// SPDX-License-Identifier: GPL-3.0-only
// Only compiled into the standalone lab APK. Never handle credentials or input events.
package com.termux.x11.screenshare;

import android.app.Activity;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Bundle;
import android.util.Log;
import android.view.*;
import android.widget.Toast;
import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public final class ChartActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG="MacChart";
    private final Socket socket=new Socket();
    private volatile boolean stopped;
    private boolean started;
    private final CountDownLatch drained=new CountDownLatch(1);
    private volatile boolean complete;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        WindowManager.LayoutParams params=getWindow().getAttributes();
        params.preferredRefreshRate=120;
        getWindow().setAttributes(params);
        SurfaceView view=new SurfaceView(this);
        view.getHolder().setFixedSize(768,784);
        view.getHolder().addCallback(this);
        setContentView(view);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {
        if (started || stopped) return;
        started=true;
        Surface surface=holder.getSurface();
        if (android.os.Build.VERSION.SDK_INT>=30)
            surface.setFrameRate(120,Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
        new Thread(()->receive(surface),"chart-reader").start();
    }
    @Override public void surfaceChanged(SurfaceHolder h,int f,int w,int height) {}
    @Override public void surfaceDestroyed(SurfaceHolder h) { cancel(); }
    @Override protected void onPause() { cancel(); super.onPause(); finish(); }
    private void cancel() {
        stopped=true;
        try { socket.close(); } catch(IOException ignored) {}
    }

    private void drain(MediaCodec codec) {
        MediaCodec.BufferInfo b=new MediaCodec.BufferInfo();
        try {
            while (!stopped) {
                int i=codec.dequeueOutputBuffer(b,20000);
                if (i<0) continue;
                if (b.size>0) {
                    long out=System.nanoTime();
                    codec.releaseOutputBuffer(i,out);
                    Log.i(TAG,"frame "+b.presentationTimeUs+" "+out);
                } else codec.releaseOutputBuffer(i,false);
                if ((b.flags&MediaCodec.BUFFER_FLAG_END_OF_STREAM)!=0) { complete=true; break; }
            }
        } catch (RuntimeException e) { cancel(); }
        finally { drained.countDown(); }
    }

    private void receive(Surface target) {
        MediaCodec codec=null;
        Thread drain=null;
        boolean ok=false;
        try {
            socket.connect(new InetSocketAddress(InetAddress.getByName("127.0.0.1"),38471),2500);
            socket.setSoTimeout(3500);
            DataInputStream in=new DataInputStream(new BufferedInputStream(socket.getInputStream()));
            MediaFormat f=MediaFormat.createVideoFormat("video/avc",768,784);
            if (android.os.Build.VERSION.SDK_INT>=30) f.setInteger(MediaFormat.KEY_LOW_LATENCY,1);
            f.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE,2_100_000);
            MediaCodec c=codec=MediaCodec.createDecoderByType("video/avc");
            c.configure(f,target,null,0);
            c.setOnFrameRenderedListener((dec,pts,ns)->Log.i(TAG,"shown "+pts+" "+ns),null);
            c.start();
            drain=new Thread(()->drain(c),"chart-decoder");
            drain.start();
            socket.getOutputStream().write(1);
            long previous=-1, end=System.nanoTime()+22_000_000_000L;
            byte[] data=new byte[2_100_000];
            for (int n=0;!stopped && n<=1440 && System.nanoTime()<end;n++) {
                int size=in.readInt();
                if (size<0 || size>data.length) throw new IOException();
                if (size==0) {
                    int i=c.dequeueInputBuffer(500000);
                    if (i<0 || previous<0) throw new IOException();
                    c.queueInputBuffer(i,0,0,previous+1,MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                    ok=drained.await(1,TimeUnit.SECONDS) && complete;
                    Thread.sleep(250);
                    break;
                }
                long pts=in.readLong();
                if (pts<=previous || pts>=12_000_000) throw new IOException();
                previous=pts;
                in.readFully(data,0,size);
                long rx=System.nanoTime();
                int i=c.dequeueInputBuffer(500000);
                if (i<0) throw new IOException();
                ByteBuffer buf=c.getInputBuffer(i);
                if (buf==null || buf.capacity()<size) throw new IOException();
                buf.clear(); buf.put(data,0,size);
                c.queueInputBuffer(i,0,size,pts,0);
                Log.i(TAG,"rx "+pts+" "+rx);
            }
        } catch (IOException | RuntimeException | InterruptedException ignored) {
            ok=false;
        } finally {
            cancel();
            if (drain!=null) try { drain.join(1000); } catch (InterruptedException ignored) {}
            if (codec!=null) codec.release();
            final boolean result=ok;
            Log.i(TAG,"done "+(ok?1:0));
            runOnUiThread(()->{
                if (!isFinishing()) {
                    Toast.makeText(this,result?"测试图结束，请登录 Mac":"测试图中断，可继续登录 Mac",Toast.LENGTH_SHORT).show();
                    finish();
                }
            });
        }
    }
}
