/*
 * The text bridge over 500 characters of the hardest text there is, on a JVM (no device):
 *   sh lorie-app/src/test/textbridge/run.sh
 *
 * The bridge itself is an InputConnection and needs the phone; what it *decides* does not: RemoteTextState turns the
 * phone's edited text into "delete n characters, then type this" (INPUT.md §5.3), and TextEdits turns that into text
 * and keys. This check replays an input method's edits through both - composing, committing, autocorrecting, Enter,
 * Tab, a click away, 250 characters of Chinese, emoji with variation selectors and ZWJ families - applies every edit
 * to a document that stands for the target, and asserts that the document ends up holding exactly what the phone
 * holds. A lost character shows as a document shorter than the phone's text, a duplicated one as a longer.
 */
package com.termux.x11.mac;

import io.github.n2ray.xdesk.input.TextEdits;

import java.util.ArrayList;
import java.util.List;

public final class TextBridgeCheck {
    /** What the target ends up holding: its document, and the keys it acted on. */
    private static final class Target implements TextEdits.Out {
        final StringBuilder document = new StringBuilder();
        final List<String> keys = new ArrayList<>();
        String prefix = "";   // what a click away left behind: the bridge no longer knows about it
        int edits, backspaces;

        @Override public void text(String s) { document.append(s); }

        @Override public void tapKey(int scan) {
            keys.add(String.valueOf(scan));
            if (scan == TextEdits.SCAN_BACKSPACE) {
                if (document.length() == 0) throw new AssertionError("backspace with nothing in the document");
                // one character (never half a surrogate pair) before the caret at the end
                document.setLength(RemoteTextState.deletionStart(document, document.length() - 1));
            } else if (scan == TextEdits.SCAN_ENTER) {
                document.append('\n');
            } else if (scan == TextEdits.SCAN_TAB) {
                document.append('\t');
            }
        }

        /** A click, an arrow, another window: the bridge forgets; what it sent stays in the document. */
        void forget(RemoteTextState state) {
            prefix += state.text();
            document.setLength(0);
            state.clear();
        }

        /** Everything the user meant to have typed, in one string. */
        String all() { return prefix + document; }
    }

    private static final RemoteTextState state = new RemoteTextState();
    private static final Target target = new Target();
    private static String editor = "";      // the phone's invisible text field
    private static int reconciles;

    /** A preedit: the input method shows it on the phone only, the target hears nothing of it. */
    private static void preedit(String s) {
        String before = target.all();
        editor = editor + s;
        check(before.equals(target.all()), "a composing change reached the target");
    }

    /**
     * The input method commits what the field holds: exactly what TextBridge does after a commit - reconcile, and when
     * the bridge refuses (it would reach back over a fence) the field follows the target again.
     */
    private static void commit() {
        RemoteTextState.Edit e = state.reconcile(editor);
        if (e == null) {
            editor = state.text();
            return;
        }
        reconciles++;
        for (int i = 0; i < e.backspaces; i++) target.tapKey(TextEdits.SCAN_BACKSPACE);
        target.backspaces += e.backspaces;
        TextEdits.emit(e.text, target);
        target.edits++;
    }

    private static void commit(String s) {
        preedit(s);
        commit();
    }

    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    private static void equal(String expected, String actual, String what) {
        if (expected.equals(actual)) return;
        int at = 0;
        while (at < expected.length() && at < actual.length() && expected.charAt(at) == actual.charAt(at)) at++;
        throw new AssertionError(what + ": differs at " + at + " of " + expected.length()
            + "\n  expected ..." + around(expected, at) + "\n  got      ..." + around(actual, at));
    }

    private static String around(String s, int at) {
        int from = Math.max(0, at - 20), to = Math.min(s.length(), at + 20);
        return s.substring(from, to).replace("\n", "\\n").replace("\t", "\\t");
    }

    public static void main(String[] args) {
        String cjk = "我们今天把桌面电脑的功能放进手机里，键盘、输入法、剪贴板都要和电脑一样可靠，"
            + "否则用户在市集上做演示的时候就会当场出错，这是最不能接受的。";
        equal("我们今天把桌面", cjk.substring(0, 7), "the test's own text");

        // --- 1. Chinese, committed the way an input method commits: a word at a time, composing first ---
        StringBuilder expected = new StringBuilder();
        for (int round = 0; round < 5; round++) {
            for (int at = 0; at < cjk.length(); at += 5) {
                String word = cjk.substring(at, Math.min(cjk.length(), at + 5));
                commit(word);
                expected.append(word);
            }
        }
        check(expected.length() >= 300, "the Chinese part is at least 300 characters, was " + expected.length());

        // --- 2. Emoji: astral plane, variation selectors, skin tone, a ZWJ family, a flag ---
        String emoji = "😀👍🏽👨‍👩‍👧‍👦🇩🇪❤️";
        commit(emoji);
        expected.append(emoji);
        equal(expected.toString(), target.all(), "emoji, as surrogates and joins");

        // --- 3. Autocorrect: the input method replaces a word it already committed ---
        commit("teh ");
        expected.append("teh ");
        editor = editor.substring(0, editor.length() - 4) + "the ";
        commit();
        expected.setLength(expected.length() - 4);
        expected.append("the ");
        equal(expected.toString(), target.all(), "autocorrect of a committed word");

        // --- 4. Enter and Tab: keys, not text, and a fence nothing goes back over ---
        commit("\n");
        expected.append('\n');
        commit("第二行\t制表符");
        expected.append("第二行\t制表符");
        equal(expected.toString(), target.all(), "Enter and Tab as keys");

        // 4b. A correction that would reach back over that fence is refused, and the field follows the target
        String kept = state.text();
        editor = kept.replace("第二行", "第一行");   // the input method rewrites the word before the Tab
        commit();
        equal(kept, state.text(), "a correction crossing a fence is refused");
        equal(editor, state.text(), "the field follows the target after a refused correction");
        equal(expected.toString(), target.all(), "a refused correction changes nothing on the target");

        // --- 5. A click away: the caret moved, everything so far is forgotten, typing starts again ---
        target.forget(state);
        editor = "";
        check(editor.isEmpty(), "the field is empty after a click away");
        commit("nach dem Klick weiter, ");
        expected.append("nach dem Klick weiter, ");

        // --- 6. Another 200 characters, then the end ---
        StringBuilder more = new StringBuilder();
        for (int i = 0; i < 200; i++) more.append((char) ('a' + i % 26));
        commit(more.toString());
        expected.append(more);

        equal(expected.toString(), target.all(), "500+ characters of CJK, emoji, autocorrect, Enter, Tab and a click");
        check(expected.length() >= 500, "500 characters went through, was " + expected.length());
        check(reconciles > 20, "the bridge made decisions throughout, not one big commit: " + reconciles);

        // --- 7. Nothing that is a line break or a tab may go out as text, and every key is one of the three ---
        for (String key : target.keys) {
            check(key.equals(String.valueOf(TextEdits.SCAN_BACKSPACE)) || key.equals(String.valueOf(TextEdits.SCAN_ENTER))
                || key.equals(String.valueOf(TextEdits.SCAN_TAB)), "an unexpected key " + key);
        }
        check(target.keys.contains(String.valueOf(TextEdits.SCAN_ENTER)), "Enter went as a key");
        check(target.keys.contains(String.valueOf(TextEdits.SCAN_TAB)), "Tab went as a key");

        // --- 8. What the bridge keeps is bounded: 5,000 characters ask for a trim, and the target is untouched by it ---
        StringBuilder huge = new StringBuilder(state.text());
        for (int i = 0; i < 5000; i++) huge.append('字');
        commit(huge.substring(state.text().length()));
        equal(state.text(), target.all().substring(target.prefix.length()), "the long commit landed unchanged");
        check(state.wantsTrim(), "5,000 characters ask for a trim");
        int before = state.text().length();
        check(state.trim(), "the trim happened");
        check(state.text().length() < before, "the trim shortened what the bridge keeps");
        StringBuilder typed = new StringBuilder(expected);
        for (int i = 0; i < 5000; i++) typed.append('字');
        equal(typed.toString(), target.all(), "the trim left the target alone");

        System.out.println("TextBridgeCheck ok: " + expected.length() + " characters, " + reconciles
            + " reconciles, " + target.backspaces + " backspaces, " + target.keys.size() + " keys, "
            + target.edits + " edits");
    }
}
