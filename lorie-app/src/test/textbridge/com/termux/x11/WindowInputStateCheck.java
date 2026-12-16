package com.termux.x11;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public final class WindowInputStateCheck {
    private static void expect(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    public static void main(String[] args) {
        Object appA=new Object(), appB=new Object(), linux=new Object();
        WindowInputState.Editors<Object> editors=new WindowInputState.Editors<>();
        expect(editors.acquire(appA,8,0x7fffffff));
        expect(editors.acquire(appB,8,0x80000000));
        expect(!editors.release(appA));
        expect(!editors.acquire(appA,8,0x7fffffff));
        expect(editors.get()==appB);
        expect(editors.acquire(appA,9,0));
        expect(!editors.acquire(appB,8,0xffffffff));
        expect(editors.release(appA));
        expect(!editors.acquire(appB,8,0xffffffff));
        expect(editors.get()==null);
        expect(editors.acquire(appA,1,0)); // old op 9 sender
        expect(editors.release(appA));

        WindowInputState.Target ime=new WindowInputState.Target();
        expect(ime.change(linux));
        long start=ime.version();
        expect(!ime.change(linux) && ime.version()==start);
        expect(ime.change(appA) && ime.change(appB) && ime.change(linux));
        expect(ime.version()!=start);

        WindowInputState.PhoneTargets phone=new WindowInputState.PhoneTargets();
        Object terminal=phone.current(null);
        expect(ime.change(terminal));
        long connection=ime.version();
        expect(!ime.change(phone.current(null)));
        phone.activeWindowChanged(); // Linux terminal -> Linux browser, same X transport
        expect(ime.change(phone.current(null)) && ime.version()!=connection);
        phone.activeWindowChanged(); // back to the terminal, discard both old connections
        expect(phone.current(null)!=terminal && ime.change(phone.current(null)));
        expect(ime.change(phone.current(appA)));
        phone.activeWindowChanged(); // a late X notification must not replace the proxy target
        expect(!ime.change(phone.current(appA)));
        expect(ime.change(phone.current(null)));
        WindowInputState keys=new WindowInputState();
        int alt=56 | (3<<16), shift=42;
        List<Integer> releases=new ArrayList<>();
        for (int i=0;i<100;i++) {
            expect(keys.key(alt,0xffe9,true));
            expect(keys.key(shift,0xffe1,true));
            expect(keys.key(shift,0xffe1,true)); // repeat
            keys.releaseKeys((packet,symbol) -> { releases.add(packet); releases.add(symbol); });
            keys.releaseKeys((packet,symbol) -> { throw new AssertionError(); });
            expect(releases.equals(Arrays.asList(shift,0xffe1,alt,0xffe9)));
            releases.clear();
            expect(!keys.key(56,0xffe9,false)); // a late up after the WM grab
            expect(keys.key(125,0xffeb,true));
            keys.clear(); // the injector released the window on blur
            expect(!keys.key(125,0xffeb,false));
            expect(keys.key(30,97,true) && keys.key(30,97,false));
            expect(!keys.key(255,0,true));
        }
        System.out.println("WindowInputStateCheck ok");
    }
}
