// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.nio.ByteBuffer;

/** A single playback thread owns the stream. No callbacks into Java. */
final class MacNativeAudio implements MacPcmPlayer.Output {
    private static native long open();
    private static native int writeFrames(long stream,ByteBuffer data,int offset,int bytes);
    private static native int start(long stream);
    private static native int metric(long stream,int key);
    private static native boolean timestamp(long stream,long[] stamp);
    private static native void release(long stream);
    private static native void restoreLead(long stream);
    private long stream;

    public void restoreReserve() { if (stream!=0) restoreLead(stream); }

    static MacNativeAudio create() {
        System.loadLibrary("xdesx_mac_audio");
        MacNativeAudio output=new MacNativeAudio();
        output.stream=open();
        return output.stream==0 ? null : output;
    }

    public int write(ByteBuffer data) {
        int frames=writeFrames(stream,data,data.position(),data.remaining());
        if (frames<0) throw new IllegalStateException("AAudio write "+frames);
        data.position(data.position()+frames*4);
        return frames;
    }
    public void start() {
        if (start(stream)<0) throw new IllegalStateException("AAudio start");
    }
    public int burst() { return metric(stream,0); }
    public int capacity() { return metric(stream,1); }
    public int underruns() { return Math.max(0,metric(stream,2)) + shortages(); }
    public int shortages() { return metric(stream,3); }
    public int callbacks() { return metric(stream,4); }
    public int padding() { return metric(stream,5); }
    public boolean timestamp(long[] stamp) { return timestamp(stream,stamp); }
    public void close() {
        if (stream!=0) release(stream);
        stream=0;
    }
}
