package com.termux.x11;

/** The key bar's profiles: taking over the one key order, editing, and what is read back. */
public final class KeyProfilesCheck {
    private static void expect(Object actual, Object wanted) {
        if (!wanted.equals(actual)) throw new AssertionError("got " + actual + ", not " + wanted);
    }

    /** The current one in [], read back from what is saved. */
    private static String shown(KeyProfiles p) {
        KeyProfiles back = new KeyProfiles(p.save(), "unused");
        expect(back.save(), p.save());
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < back.size(); i++)
            s.append(i == back.current() ? "[" + back.name(i) + "]" : back.name(i)).append(' ');
        return s + back.keys();
    }

    public static void main(String[] args) {
        expect(new KeyProfiles(null, null).keys(), KeyProfiles.START);
        KeyProfiles p = new KeyProfiles(null, "Esc \\ |");
        expect(shown(p), "[] Esc \\ |");
        expect(p.accepts("默认", -1, "默认"), false);
        expect(p.accepts("默认", 0, "默认"), true);
        p.delete();
        expect(p.size(), 1);

        p.add(" Mac\t共享\n", p.keys());
        p.setKeys("⌘ ⌥");
        expect(shown(p), " [Mac 共享] ⌘ ⌥");
        p.add("终端", "");
        expect(shown(p), " Mac 共享 [终端] ");
        expect(p.accepts("mac 共享", -1, "默认"), false);
        expect(p.accepts("mac 共享", 1, "默认"), true);
        expect(p.accepts(" \n", -1, "默认"), false);
        expect(p.accepts("一二三四五六七八九十一二三四五六七八九十", -1, "默认"), true);
        expect(p.accepts("一二三四五六七八九十一二三四五六七八九十一", -1, "默认"), false);

        expect(p.canMove(1), false);
        p.move(1);
        p.move(-1);
        expect(shown(p), " [终端] Mac 共享 ");
        p.rename("Shell");
        p.select(2);
        p.delete();
        expect(shown(p), " [Shell] ");
        p.select(0);
        p.delete();
        expect(shown(p), "[Shell] ");

        // Text that is not a save of ours falls back to the old key order
        for (String broken : new String[] {"", "x\na\tEsc", "0", "0\nno tab"})
            expect(new KeyProfiles(broken, "Tab").save(), "0\n\tTab");
        expect(new KeyProfiles("9\na\tEsc\nb\tTab", null).keys(), "Tab");
        System.out.println("KeyProfilesCheck ok");
    }
}
