package com.termux.x11;

import static com.termux.x11.DirectWindowQueue.Action.*;
import static com.termux.x11.DirectWindowQueue.Delay.*;

public final class DirectWindowQueueCheck {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }
    public static void main(String[] args) {
        DirectWindowQueue<Object,Object> q=new DirectWindowQueue<>();
        Object old=new Object(), next=new Object();
        Object a=new Object(), b=new Object(), c=new Object();
        check(q.available(old));
        q.submitted(old,a);
        q.submitted(old,b);
        check(!q.available(old));
        check(q.released(a)==CLOSE_FRAME);
        check(q.available(old));
        // A static app can go back to X even if it never posts another image.
        check(q.released(b)==REPLAY && q.released(b)==IGNORE);
        q.submitted(old,a);
        q.submitted(old,b);
        q.supersede();
        check(q.released(b)==CLOSE_FRAME && q.released(a)==CLOSE_FRAME);
        // Two delayed callbacks from an output that resized, newest first.
        q.submitted(old,a);
        q.submitted(old,b);
        check(!q.retire(old) && q.released(b)==CLOSE_FRAME);
        check(!q.available(old) && q.available(next));
        q.submitted(next,c);
        check(q.released(a)==CLOSE_READER && q.released(c)==REPLAY);
        check(q.retire(next) && q.size()==0);
        // A late release from a previous reader cannot displace the new frame.
        q.submitted(old,a);
        q.submitted(next,c);
        check(q.released(c)==REPLAY && q.released(a)==CLOSE_FRAME);

        // A single outstanding buffer never delays the next frame.
        q.submitted(old,a);
        check(q.defer(old)==NONE);
        q.submitted(old,b);
        check(q.defer(next)==NONE && q.defer(old)==START);
        for (int i=0;i<100;i++) check(q.defer(old)==REPLACE);
        check(q.takeWaiting(false)==null);
        check(q.released(a)==CLOSE_FRAME && q.takeWaiting(false)==old);
        check(q.takeWaiting(true)==null);
        q.submitted(old,c);
        check(q.defer(old)==START);
        // The deadline authorizes the X path, never early buffer reuse.
        check(q.takeWaiting(true)==old && !q.available(old));
        q.supersede();
        check(q.released(c)==CLOSE_FRAME && q.released(b)==CLOSE_FRAME);

        // Resize while waiting. A superseded reader cannot resume the new one.
        q.submitted(old,a);
        q.submitted(old,b);
        check(q.defer(old)==START && !q.retire(old));
        check(q.released(a)==CLOSE_FRAME && q.takeWaiting(false)==null);
        q.submitted(next,c);
        check(q.defer(next)==START);
        check(q.released(b)==CLOSE_READER && q.takeWaiting(false)==next);
        check(q.released(c)==REPLAY);

        // Static window displaced by occlusion, including newest-first release.
        q.submitted(old,a);
        q.submitted(old,b);
        check(q.defer(old)==START && q.released(b)==REPLAY);
        check(q.takeWaiting(false)==old && q.released(a)==CLOSE_FRAME);
        check(q.size()==0 && q.takeWaiting(true)==null);

        // A delayed callback after close cannot replay or release a reader twice.
        q.submitted(old,a);
        q.submitted(old,b);
        check(q.defer(old)==START);
        q.supersede();
        check(!q.retire(old) && q.takeWaiting(true)==null);
        check(q.released(b)==CLOSE_FRAME && q.released(a)==CLOSE_READER);
        check(q.released(a)==IGNORE && q.size()==0);
    }
}
