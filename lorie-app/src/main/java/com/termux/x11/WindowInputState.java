package com.termux.x11;

/** Ordering for the independent X proxy sockets. No Android or X calls under the owner lock. */
final class WindowInputState {
    /** A phone IME may keep calling its old connection, even across A → B → A. */
    static final class Target {
        private Object owner;
        private long version;
        boolean change(Object next) {
            if (owner==next) return false;
            owner=next;
            version++;
            return true;
        }
        long version() { return version; }
    }

    /** The panel emits one x-active-changed per Wnck active-window transition.
     * Linux windows share an input transport, never an IME identity. Rotate
     * even on A -> B -> A and while a proxy still holds a delayed focus claim. */
    static final class PhoneTargets {
        private Object linux=new Object();
        void activeWindowChanged() { linux=new Object(); }
        Object current(Object proxy) { return proxy==null ? linux : proxy; }
    }

    static final class Editors<T> {
        private volatile T current;
        private long newest;

        T get() { return current; }

        synchronized boolean acquire(T window,int high,int low) {
            // client.c op 9 encodes a CLOCK_MONOTONIC timestamp as high+1,low.
            // Older clients send 1,0, which cannot be compared across windows.
            long stamp=((long)(high-1)<<32) | (low & 0xffffffffL);
            if (stamp!=0 && stamp<newest) return false;
            if (stamp!=0) newest=stamp;
            current=window;
            return true;
        }

        synchronized boolean release(T window) {
            if (current!=window) return false;
            current=null;
            // Preserve the last claim even while a Linux application is active.
            return true;
        }
    }

    // X sends a grab's final key-up to the grab owner. Remember which keys
    // actually crossed the proxy so Alt, Shift and Super cannot remain down.
    // Index is the X keycode minus 8. The packet also carries the XKB locks.
    private final int[] packets=new int[248], symbols=new int[248];

    boolean key(int packet,int symbol,boolean down) {
        int scan=packet & 0xffff;
        if (scan==0 || scan>=packets.length || (!down && packets[scan]==0)) return false;
        packets[scan]=down ? packet : 0;
        symbols[scan]=symbol;
        return true;
    }

    interface Release<E extends Exception> { void up(int packet,int symbol) throws E; }

    <E extends Exception> void releaseKeys(Release<E> release) throws E {
        for (int i=0;i<packets.length;i++) {
            int packet=packets[i];
            if (packet==0) continue;
            packets[i]=0;
            release.up(packet,symbols[i]);
        }
    }

    void clear() { java.util.Arrays.fill(packets,0); }
}
