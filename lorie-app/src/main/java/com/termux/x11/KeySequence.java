package com.termux.x11;

/** Only distinct presses on the same live viewer count. No first-key vote. */
final class KeySequence {
    private final java.util.BitSet held=new java.util.BitSet();
    private java.lang.ref.WeakReference<Object> owner;
    private long previous;

    synchronized void reset() {
        owner=null;
        previous=0;
        held.clear();
    }

    synchronized boolean press(Object viewer,int scan,boolean down,long now) {
        if (viewer==null || scan<0 || scan>767) { reset(); return false; }
        if (owner==null || owner.get()!=viewer) {
            reset();
            owner=new java.lang.ref.WeakReference<>(viewer);
        }
        if (!down) { held.clear(scan); return false; }
        if (held.get(scan)) return false;
        held.set(scan);
        long gap=now-previous;
        boolean next=previous!=0 && gap>0 && gap<=260000000L;
        previous=now;
        return next;
    }
}
