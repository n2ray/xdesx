// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

public final class MacSeventhRoundCheck {
    private static void check(boolean value) {
        if (!value) throw new AssertionError();
    }
    public static void main(String[] args) throws Exception {
        java.util.Map<String,Boolean> options=new java.util.HashMap<>();
        android.content.SharedPreferences prefs=(android.content.SharedPreferences)
                java.lang.reflect.Proxy.newProxyInstance(MacSeventhRoundCheck.class.getClassLoader(),
                    new Class<?>[]{android.content.SharedPreferences.class}, (proxy,method,values) -> {
                        if (!method.getName().equals("getBoolean")) throw new AssertionError();
                        return options.getOrDefault((String)values[0],(Boolean)values[1]);
                    });
        MacPerformance original=MacPerformance.fromPreferences(prefs);
        check(!original.lowDelay && !original.splitAudio && !original.nativeAudio
                && !original.catchUp && !original.interactiveVideo);
        options.put(MacPerformance.LOW_DELAY,true);
        MacPerformance candidate=MacPerformance.fromPreferences(prefs);
        check(candidate.splitAudio && candidate.nativeAudio && candidate.interactiveVideo
                && candidate.catchUp && !candidate.fastAudio && !candidate.window
                && !candidate.source && !candidate.direct);
        options.put("mac-native-audio",false);
        check(!MacPerformance.fromPreferences(prefs).nativeAudio);
        options.put(MacPerformance.LOW_DELAY,false);
        check(!MacPerformance.fromPreferences(prefs).splitAudio);
        MacJitter.Guard guard=new MacJitter.Guard();
        check(guard.target(9,192)==3 && guard.target(9,241)==9 && guard.target(9,0)==9);
        guard.shortage(1);
        guard.shortage(1000000000L);
        check(guard.enabled(240));
        guard.shortage(2000000001L);
        guard.shortage(2500000000L);
        check(guard.enabled(192));
        guard.shortage(2900000000L);
        check(!guard.enabled(192) && guard.target(8,192)==8);
        guard.reset();
        check(guard.enabled(192));
        MediaClock clock=new MediaClock();
        clock.lowDelay=clock.interactiveVideo=clock.splitAudio=clock.nativeAudio=true;
        long now=2000000000L;
        clock.audio.update(1,1L<<32,0);
        clock.played(1,0,now+140000000L,now);
        clock.interact(now);
        check(clock.videoDeadline(now,now+140000000L)==now);
        MacFourthRoundCheck.Factory f=new MacFourthRoundCheck.Factory();
        f.unavailable=true;
        MacPcmPlayer p=new MacPcmPlayer(f,true,new MacFourthRoundCheck.TestSink());
        p.start();
        try {
            for (int i=1;i<=6;i++) MacFourthRoundCheck.send(p,i);
            MacFourthRoundCheck.waitFor(p,f.track,2880);
            check(p.fallbacks==1 && p.backend==1 && p.drops==0);
        } finally { p.close(); check(p.awaitStop(1000)); }
    }
}
