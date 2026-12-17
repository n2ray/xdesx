package com.termux.x11;

import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Set;

/** Called under the window's lock. Each frame has exactly one native release.
 * A retired reader is closed only after the last such callback finishes. */
final class DirectWindowQueue<R,F> {
    enum Action { IGNORE, CLOSE_FRAME, CLOSE_READER, REPLAY }
    enum Delay { NONE, START, REPLACE }

    private final IdentityHashMap<F,R> pending=new IdentityHashMap<>();
    private final Set<R> retired=Collections.newSetFromMap(new IdentityHashMap<>());
    private F latest;
    private R waiting;

    int size() { return pending.size(); }
    boolean available(R reader) { return pending.size()<2 && !retired.contains(reader); }
    void submitted(R reader,F frame) {
        pending.put(frame,reader);
        latest=frame;
    }

    // The frame thread holds the newest image in its ordinary paused-image
    // slot. Do not extend the deadline when a newer image replaces it.
    Delay defer(R reader) {
        if (pending.size()<2 || latest==null || pending.get(latest)!=reader ||
                retired.contains(reader)) return Delay.NONE;
        if (waiting==reader) return Delay.REPLACE;
        waiting=reader;
        return Delay.START;
    }

    R takeWaiting(boolean timedOut) {
        if (waiting==null || (!timedOut && !available(waiting))) return null;
        R result=waiting;
        waiting=null;
        return result;
    }

    void supersede() { latest=null; waiting=null; }

    boolean retire(R reader) {
        if (waiting==reader) waiting=null;
        if (!pending.containsValue(reader)) return true;
        retired.add(reader);
        return false;
    }

    Action released(F frame) {
        R reader=pending.remove(frame);
        if (reader==null) return Action.IGNORE;
        boolean last=latest==frame;
        if (last) latest=null;
        if (retired.contains(reader)) {
            if (pending.containsValue(reader)) return Action.CLOSE_FRAME;
            retired.remove(reader);
            return Action.CLOSE_READER;
        }
        return last ? Action.REPLAY : Action.CLOSE_FRAME;
    }
}
