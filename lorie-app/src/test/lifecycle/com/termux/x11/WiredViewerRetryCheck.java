package com.termux.x11;

import static com.termux.x11.WiredViewerRetry.Step.*;

/** A refused direct launch may prepare one viewer on our phone display, even if authorization arrives later. */
public final class WiredViewerRetryCheck {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    private static WiredViewerRetry rejected() {
        WiredViewerRetry r = new WiredViewerRetry();
        check(r.denied(2, true, true, true));
        check(r.pending() && r.targets(2) && !r.targets(3));
        return r;
    }

    public static void main(String[] args) {
        WiredViewerRetry normal = new WiredViewerRetry();
        check(!normal.pending());
        check(!normal.denied(0, true, true, true));
        check(!normal.denied(2, false, true, true));   // Hot plug.
        check(!normal.denied(2, true, false, true));   // Cast, car or virtual.
        check(!normal.denied(2, true, true, false));   // Existing viewer.
        check(!normal.pending());

        WiredViewerRetry cold = rejected();
        check(cold.next(2,false,false,false,9000)==WAIT_SERVICE);
        check(cold.next(2,true,false,false,52000)==START_PHONE);
        check(cold.next(2,true,true,false,52010)==USE_PHONE);
        check(cold.next(2,true,true,false,52100)==USE_PHONE);
        check(cold.next(2,true,true,true,52101)==MOVE);
        check(!cold.pending() && !cold.denied(2,true,true,true));
        check(cold.next(2,true,true,true,52102)==CANCEL);

        WiredViewerRetry lost = rejected();
        check(lost.next(-1,false,false,false,100)==CANCEL);
        check(!lost.pending());
        WiredViewerRetry changed = rejected();
        check(changed.next(2,true,false,false,100)==START_PHONE);
        check(changed.next(3,true,true,true,150)==CANCEL);
        check(!changed.pending());
        WiredViewerRetry failed = rejected();
        check(failed.next(2,true,false,false,100)==START_PHONE);
        check(failed.next(2,true,false,false,101)==FAILED);
        check(!failed.pending());
        WiredViewerRetry stuck = rejected();
        check(stuck.next(2,true,false,false,100)==START_PHONE);
        check(stuck.next(2,true,true,false,5099)==USE_PHONE);
        check(stuck.next(2,true,true,false,5100)==FAILED);
        check(!stuck.pending());
    }
}
