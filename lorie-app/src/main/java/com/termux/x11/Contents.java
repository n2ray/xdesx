package com.termux.x11;

import android.os.Handler;
import android.os.Looper;

import java.util.ArrayList;
import java.util.List;

/**
 * The window exchange's registry (DISPLAY.md §0, §1.5): every ContentSource other than Android apps
 * and Termux sessions (those keep their own paths in the shell) registers here, and the
 * chooser lists them. Phase 1: one content full screen on the target display.
 *
 * UI thread only, except register(), which may come from any thread.
 */
final class Contents {

    /** What a source may ask of the shell; all calls on the UI thread. */
    interface Host {
        /** The display contents go to now (TargetDisplay), or Display.INVALID_DISPLAY. */
        int targetDisplayId();

        /**
         * Put the X desktop on the target display, starting the default (or the "apps only")
         * session if none runs, then run {@code then} once X is connected. Runs {@code failed} with
         * a reason if it can't.
         */
        void needDesktop(Runnable then, ContentSource.Result failed, String key);

        /**
         * Free the target display for a content that draws itself (a Mac stream): the Android app
         * goes behind, the desktop is left running. The source then starts its own activity there.
         */
        void freeDisplay();

        /**
         * Whether this content is still the one to open. A source that had to wait (a Mac connecting) asks before it
         * takes the display: the user may have chosen something else meanwhile, which must not be covered or suspended.
         */
        default boolean wanted(String key) { return true; }

        /**
         * Open a key the normal way (chooseKey): a source that needs content on the screen after an action of
         * its own (a Mac app's save dialog, quitApp's SAVE).
         */
        void open(String key);

        /** Something about this content changed that the phone UI shows (title, running state). */
        void contentChanged();

        /** The content ended on its own (its activity was destroyed, the stream failed, its display went away). */
        void contentEnded(String key);

        /**
         * The content disappeared on its own — a Mac app quit or a window closed on the Mac, a Linux window
         * closed: xdesx shows the previous content, or the Launchpad home (MACMENU.md §8).
         */
        void contentGone(String key);
    }

    private static final ArrayList<ContentSource> sources = new ArrayList<>();
    private static Host host;
    private static final Handler ui = new Handler(Looper.getMainLooper());

    private Contents() { }

    static void register(final ContentSource s) {
        ui.post(() -> {
            for (ContentSource o : sources) if (o.prefix().equals(s.prefix())) return;
            sources.add(s);
            s.setListener(() -> { if (host != null) host.contentChanged(); });
            if (host != null) host.contentChanged();
        });
    }

    static void setHost(Host h) {
        host = h;
    }

    static Host host() {
        return host;
    }

    static List<ContentSource> sources() {
        return sources;
    }

    /** The source a key belongs to, or null (Android "a:" and session "t:" keys are not here). */
    static ContentSource sourceOf(String key) {
        if (key == null) return null;
        for (ContentSource s : sources) if (key.startsWith(s.prefix())) return s;
        return null;
    }
}
