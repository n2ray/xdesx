package com.termux.x11;

import android.hardware.HardwareBuffer;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.MessageQueue;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.IOException;

/** Optional API 36 presentation. The X proxy always keeps its last acknowledged
 * snapshot. A peer can borrow at most two additional images out of a reader's
 * five. The remaining two slots are available to acquireLatestImage(). */
final class DirectWindow {
    interface Replay { boolean show(ImageReader reader, Image image); }
    interface Drain { void resume(ImageReader reader, boolean timedOut); }

    private static final long MAX_DEFER_MS=40;
    private final Handler frames;
    private final Replay replay;
    private final Drain drain;
    private final Runnable deadline=() -> resume(true);
    private final DirectWindowQueue<ImageReader,Frame> queue=new DirectWindowQueue<>();
    private final boolean trace=DesktopExperiment.trace();
    private int display=-1, submitted, returned, proxyFrames, replays, declined;
    private int waits, coalesced, timeouts;
    private boolean disabled, closed;

    DirectWindow(Handler frames, Replay replay, Drain drain) {
        this.frames=frames;
        this.replay=replay;
        this.drain=drain;
    }

    private static native boolean offer(int cookie, HardwareBuffer buffer, Frame image);

    // At two outstanding buffers, an immediate X round trip would revoke
    // the lease. Wait for one release, with a bounded fallback for stalls.
    synchronized boolean defer(ImageReader src,boolean replaced) {
        switch (queue.defer(src)) {
            case START:
                frames.removeCallbacks(deadline);
                if (!frames.postDelayed(deadline,MAX_DEFER_MS)) {
                    queue.takeWaiting(true);
                    return false;
                }
                ++waits;
                return true;
            case REPLACE:
                if (replaced) ++coalesced;
                return true;
            default:
                return false;
        }
    }

    private void resume(boolean timedOut) {
        ImageReader src;
        synchronized (this) {
            src=queue.takeWaiting(timedOut);
            if (src==null || closed) return;
            if (timedOut) ++timeouts;
            else frames.removeCallbacks(deadline);
        }
        drain.resume(src,timedOut);
    }

    synchronized boolean submit(int displayId,int cookie, ImageReader src, Image image, HardwareBuffer buffer) {
        if (disabled || cookie==0 || !queue.available(src) || buffer.getWidth()!=src.getWidth() ||
                buffer.getHeight()!=src.getHeight()) return false;
        display=displayId;
        Frame frame=new Frame(src,image);
        try {
            if (!offer(cookie,buffer,frame)) { ++declined; return false; }
        } catch (LinkageError error) {
            disabled=true;
            Log.w("Xdesx","Direct window unavailable",error);
            return false;
        }
        queue.submitted(src,frame);
        ++submitted;
        if (submitted==1 || (trace && submitted%120==0))
            Log.i("Xdesx","direct window "+src.getWidth()+"x"+src.getHeight()+
                    " submitted="+submitted+" released="+returned+" pending="+queue.size()+" display="+display);
        return true;
    }

    // A newer image went through the proxy. Its X ack owns its lifetime.
    synchronized void sentToProxy(boolean replayed) {
        queue.supersede();
        ++proxyFrames;
        if (replayed) ++replays;
    }

    synchronized void stop(int displayId) {
        closed=true;
        display=displayId;
        queue.supersede();
        report(queue.size()==0 ? "drained" : "closing");
    }

    private void report(String state) {
        if (trace) Log.i("Xdesx","direct stats display="+display+" state="+state+
                " submitted="+submitted+" released="+returned+" pending="+queue.size()+
                " proxy="+proxyFrames+" replayed="+replays+" declined="+declined+
                " waits="+waits+" coalesced="+coalesced+" timeouts="+timeouts);
    }

    synchronized void closeWhenReleased(ImageReader reader) {
        if (queue.retire(reader)) reader.close();
    }

    private void finish(Frame frame, boolean running) {
        synchronized (this) {
            DirectWindowQueue.Action action=queue.released(frame);
            if (action==DirectWindowQueue.Action.IGNORE) return;
            ++returned;
            // A direct buffer still current when released was displaced by an X
            // transaction or scene teardown. Replay it even for a static producer.
            if (action!=DirectWindowQueue.Action.REPLAY || !running || !replay.show(frame.reader,frame.image))
                frame.image.close();
            if (action==DirectWindowQueue.Action.CLOSE_READER) frame.reader.close();
            if (closed && queue.size()==0) report("drained");
        }
        if (running) resume(false);
    }

    // Keep an independent poller alive when the owning window thread exits.
    // Never block a Binder callback or return an in-use buffer to ImageReader.
    private static final class Releases {
        static final Handler handler;
        static {
            HandlerThread thread=new HandlerThread("xdesx-direct-release");
            thread.start();
            handler=new Handler(thread.getLooper());
        }
    }

    private final class Frame {
        final ImageReader reader;
        final Image image;
        Frame(ImageReader reader,Image image) { this.reader=reader; this.image=image; }

        @SuppressWarnings("unused") // ASurfaceTransaction_OnBufferRelease
        private void released(int fence) {
            if (fence<0) { ready(); return; }
            ParcelFileDescriptor fd=ParcelFileDescriptor.adoptFd(fence);
            Releases.handler.post(() -> {
                MessageQueue q=Releases.handler.getLooper().getQueue();
                q.addOnFileDescriptorEventListener(fd.getFileDescriptor(),
                        MessageQueue.OnFileDescriptorEventListener.EVENT_INPUT,(ignored,events) -> {
                            try { fd.close(); } catch (IOException ignoredClose) { }
                            if ((events & MessageQueue.OnFileDescriptorEventListener.EVENT_INPUT)!=0 &&
                                    (events & MessageQueue.OnFileDescriptorEventListener.EVENT_ERROR)==0) ready();
                            else Log.w("Xdesx","Invalid direct release fence; retaining image");
                            return 0;
                        });
            });
        }

        private void ready() {
            if (!frames.post(() -> finish(this,true)))
                Releases.handler.post(() -> finish(this,false));
        }
    }
}
