// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import java.util.ArrayDeque;
import java.util.Arrays;

/** Single producer, single codec. A full queue applies backpressure, never evicts a reference. */
final class PictureQueue implements AutoCloseable {
    interface Consumer { void feed(byte[] bytes,long first,int flags,long due,int generation); }
    private static final int LIMIT=8*1024*1024;
    private final ArrayDeque<Frame> queue=new ArrayDeque<>();
    private final Thread worker;
    private int bytes;
    private boolean closed;
    private static final class Frame {
        final byte[] data;
        final long first,due;
        final int flags,generation;
        Frame(byte[] data,int size,long first,int flags,long due,int generation) {
            // The HEVC reassembler reuses its scratch space on the next access unit.
            this.data=Arrays.copyOf(data,size);
            this.first=first;
            this.flags=flags;
            this.due=due;
            this.generation=generation;
        }
    }

    PictureQueue(Consumer sink) { this(sink, error -> { throw error; }); }
    PictureQueue(Consumer sink,java.util.function.Consumer<RuntimeException> failure) {
        worker=new Thread(() -> {
            try {
                for (;;) {
                    Frame f=take();
                    if (f==null) return;
                    sink.feed(f.data,f.first,f.flags,f.due,f.generation);
                }
            } catch (InterruptedException stopped) {
                Thread.currentThread().interrupt();
            } catch (RuntimeException error) {
                close();
                failure.accept(error);
            } finally { close(); }
        },"mac-video-submit");
        worker.start();
    }

    synchronized boolean put(byte[] data,int size,long first,int flags,long due,int generation) {
        if (size<=0 || size>LIMIT || size>data.length) return false;
        while (!closed && (queue.size()>=16 || size>LIMIT-bytes)) {
            try { wait(); }
            catch (InterruptedException stopped) {
                Thread.currentThread().interrupt();
                return false;
            }
        }
        if (closed) return false;
        queue.addLast(new Frame(data,size,first,flags,due,generation));
        bytes+=size;
        notifyAll();
        return true;
    }

    private synchronized Frame take() throws InterruptedException {
        while (!closed && queue.isEmpty()) wait();
        if (closed) return null;
        Frame f=queue.removeFirst();
        bytes-=f.data.length;
        notifyAll();
        return f;
    }

    @Override public synchronized void close() {
        closed=true;
        queue.clear();
        bytes=0;
        notifyAll();
        worker.interrupt();
    }
    void join() throws InterruptedException { worker.join(300); }
}
