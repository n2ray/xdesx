package com.termux.x11;

import static com.termux.x11.DirectWindowQueue.Action.*;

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
    }
}
