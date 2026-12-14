package com.termux.x11.screenshare;

import com.termux.x11.mac.Passthrough;
import java.util.Arrays;

public final class MacRelayCheck implements Passthrough {
    private static final byte[] KEY = {0,0,0,1,103,7,0,0,0,1,104,8,0,0,0,1,101,9};
    private boolean ready, ended, audio;
    public boolean directSound() { return audio; }
    private int opens, frames, requests;
    private Runnable request;

    private static void check(boolean ok) { if (!ok) throw new AssertionError(); }
    private MacRelay relay() {
        return new MacRelay((id, ask) -> {
            check(id == 387);
            opens++;
            request = ask;
            return this;
        }, 387, false, 100, () -> requests++);
    }
    public boolean parameters(byte[] config,int w,int h) {
        check(Arrays.equals(config, Arrays.copyOf(KEY, 12)));
        return w==1920 && h==1080;
    }
    public boolean frame(byte[] bytes,int n,long pts,boolean key) {
        check(pts==(audio ? 987 : 123) && (frames!=0 || key));
        frames++;
        return true;
    }
    public void cursorShape(byte[] png,int at,int len,float w,float h,float x,float y) {}
    public void cursorPosition(float x,float y,boolean shown) {}
    public boolean alive() { return !ended; }
    public boolean confirmed() { return ready && alive(); }
    public void end() { ended = true; }

    private void run() {
        MacRelay incompatible = new MacRelay(new Passthrough.Provider() {
            @Override public boolean accepts(int w, int h) { return w <= 1920 && h <= 1080; }
            @Override public Passthrough open(int id, Runnable request) {
                throw new AssertionError("incompatible Mac took over the desktop");
            }
        }, 387, false, 100, () -> requests++);
        check(!incompatible.forward(KEY, KEY.length, 123000, true, 2560, 1600));
        check(incompatible.failed(200) && incompatible.revoke() == null);
        MacRelay pending = relay();
        check(!pending.failed(999) && requests == 0);
        check(!pending.failed(1000) && !pending.failed(1001) && requests == 1);
        check(!pending.failed(1900) && requests == 2);
        check(pending.failed(4601) && requests == 2);
        pending.revoke();
        requests = 0;
        MacRelay r = relay();
        check(!r.forward(KEY, KEY.length, 123000, false,1920,1080) && opens==0);
        check(r.forward(KEY,KEY.length,123000,true,1920,1080) && opens==1);
        check(r.confirmed()==null && !r.failed(1000) && r.failed(4601));
        ready=true;
        check(r.confirmed()==this && !r.failed(10000));
        request.run();
        check(requests==1);
        check(r.forward(KEY,KEY.length,123000,false,1920,1080) && frames==2);
        audio = true;
        check(r.forward(KEY, KEY.length, 123000, 987000, false, 1920, 1080) && frames == 3);
        audio = false;
        check(r.forward(KEY, KEY.length, 123000, 987000, false, 1920, 1080) && frames == 4);
        byte[] changed = KEY.clone();
        changed[5]++;
        check(!r.forward(changed,changed.length,123000,true,1920,1080) && r.failed(500));
        r.revoke().end();
        request.run();
        check(requests==1 && r.confirmed()==null && r.revoke()==null);
        check(!r.forward(KEY,KEY.length,123000,true,1920,1080) && opens==1);
        ended=ready=false;
        MacRelay oversized = relay();
        check(!oversized.forward(KEY,KEY.length,123000,true,3840,2160) && oversized.failed(101));
        oversized.revoke().end();
    }
    public static void main(String[] args) { new MacRelayCheck().run(); }
}
