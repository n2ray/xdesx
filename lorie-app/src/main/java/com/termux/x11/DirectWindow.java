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

    private final Handler frames;
    private final Replay replay;
    private final DirectWindowQueue<ImageReader,Frame> queue=new DirectWindowQueue<>();
    private int submitted, returned;
    private boolean disabled;

    DirectWindow(Handler frames, Replay replay) {
        this.frames=frames;
        this.replay=replay;
    }

    private static native boolean offer(int cookie, HardwareBuffer buffer, Frame image);

    synchronized boolean submit(int cookie, ImageReader src, Image image, HardwareBuffer buffer) {
        if (disabled || cookie==0 || !queue.available(src) || buffer.getWidth()!=src.getWidth() ||
                buffer.getHeight()!=src.getHeight()) return false;
        Frame frame=new Frame(src,image);
        try {
            if (!offer(cookie,buffer,frame)) return false;
        } catch (LinkageError error) {
            disabled=true;
            Log.w("Xdesx","Direct window unavailable",error);
            return false;
        }
        queue.submitted(src,frame);
        ++submitted;
        if (submitted==1 || (DesktopExperiment.trace() && submitted%120==0))
            Log.i("Xdesx","direct window "+src.getWidth()+"x"+src.getHeight()+
                    " submitted="+submitted+" released="+returned+" pending="+queue.size());
        return true;
    }

    // A newer image went through the proxy. Its X ack owns its lifetime.
    synchronized void supersede() { queue.supersede(); }

    synchronized void closeWhenReleased(ImageReader reader) {
        if (queue.retire(reader)) reader.close();
    }

    private synchronized void finish(Frame frame, boolean running) {
        DirectWindowQueue.Action action=queue.released(frame);
        if (action==DirectWindowQueue.Action.IGNORE) return;
        ++returned;
        // A direct buffer still current when released was displaced by an X
        // transaction or scene teardown. Replay it even for a static producer.
        if (action==DirectWindowQueue.Action.REPLAY && running && replay.show(frame.reader,frame.image)) return;
        frame.image.close();
        if (action==DirectWindowQueue.Action.CLOSE_READER) frame.reader.close();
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
