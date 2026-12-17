package com.termux.x11;

import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Set;

/** Called under the window's lock. Each frame has exactly one native release.
 * A retired reader is closed only after the last such callback finishes. */
final class DirectWindowQueue<R,F> {
    enum Action { IGNORE, CLOSE_FRAME, CLOSE_READER, REPLAY }

    private final IdentityHashMap<F,R> pending=new IdentityHashMap<>();
    private final Set<R> retired=Collections.newSetFromMap(new IdentityHashMap<>());
    private F latest;

    int size() { return pending.size(); }
    boolean available(R reader) { return pending.size()<2 && !retired.contains(reader); }
    void submitted(R reader,F frame) {
        pending.put(frame,reader);
        latest=frame;
    }

    void supersede() { latest=null; }

    boolean retire(R reader) {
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
