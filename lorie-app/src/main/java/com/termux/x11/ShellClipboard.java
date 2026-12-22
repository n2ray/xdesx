package com.termux.x11;

import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;

/** The framework handles user/device IDs, listener registration and the version-specific clipboard protocol. */
final class ShellClipboard {
    private final ClipboardManager manager;
    private ClipboardManager.OnPrimaryClipChangedListener watching;
    /** What the clipboard held before lend(), and whether our text is there now. */
    private ClipData kept;
    private boolean lent;
    ShellClipboard() throws ReflectiveOperationException {
        // A manager from systemContext.getSystemService retains the package "android".
        // Construct the framework manager with the shell's own attribution instead.
        manager = ClipboardManager.class.getConstructor(Context.class, Handler.class)
                .newInstance(AppDisplay.shellContext(), new Handler(Looper.getMainLooper()));
    }

    /**
     * A password manager's copy (ClipDescription.EXTRA_IS_SENSITIVE, Android 13): not for the other devices. Before the
     * injector's watch they got the phone's copies only while xdesx had the focus (audit, 17 November).
     */
    static boolean sensitive(ClipData clip) {
        android.os.PersistableBundle extras = clip.getDescription() != null ? clip.getDescription().getExtras() : null;
        return extras != null && extras.getBoolean("android.content.extra.IS_SENSITIVE", false);
    }

    /** Null when the clipboard holds no text, or text marked sensitive. */
    String text() throws ReflectiveOperationException {
        ClipData clip = manager.getPrimaryClip();
        if (clip == null || clip.getItemCount() == 0 || clip.getItemAt(0).getText() == null || sensitive(clip)) return null;
        return clip.getItemAt(0).getText().toString();
    }

    synchronized void watch(Runnable onChange) {
        if (watching != null) return;
        ClipboardManager.OnPrimaryClipChangedListener listener = () -> {
            try { onChange.run(); }
            catch (RuntimeException e) { android.util.Log.w("XdesxInjector", "Clipboard callback failed", e); }
        };
        manager.addPrimaryClipChangedListener(listener);
        watching = listener;
    }

    synchronized void unwatch() {
        if (watching == null) return;
        try { manager.removePrimaryClipChangedListener(watching); }
        catch (RuntimeException e) { android.util.Log.w("XdesxInjector", "Clipboard listener removal failed", e); }
        watching = null;
    }

    private static final String TYPED = "xdesx-typed";

    /**
     * Holds text for one paste, until {@link #giveBack}. Marked sensitive: no preview, not for the other devices (text()).
     * False, with nothing changed, when what is there now could not be put back: a file or a picture is readable only
     * through the copying app's own permission.
     */
    synchronized boolean lend(String text) throws ReflectiveOperationException {
        ClipData now = manager.getPrimaryClip();
        if (!lent || !typed(now)) { // the first, or something was copied since the last
            if (now != null && !restorable(now)) return false;
            kept = now;
        }
        ClipDescription about = new ClipDescription(TYPED, new String[]{ClipDescription.MIMETYPE_TEXT_PLAIN});
        android.os.PersistableBundle extras = new android.os.PersistableBundle();
        extras.putBoolean("android.content.extra.IS_SENSITIVE", true);
        extras.putBoolean("com.android.systemui.SUPPRESS_CLIPBOARD_OVERLAY", true); // honoured for the shell's clips
        about.setExtras(extras);
        manager.setPrimaryClip(new ClipData(about, new ClipData.Item(text)));
        lent = true;
        return true;
    }

    private static boolean typed(ClipData clip) {
        return clip != null && TYPED.contentEquals(String.valueOf(clip.getDescription().getLabel()));
    }

    private static boolean restorable(ClipData clip) {
        for (int i = 0; i < clip.getItemCount(); i++)
            if (clip.getItemAt(i).getUri() != null || clip.getItemAt(i).getIntent() != null) return false;
        return true;
    }

    /** Puts back what lend() replaced, unless something was copied meanwhile. */
    synchronized void giveBack() throws ReflectiveOperationException {
        if (!lent) return;
        ClipData before = kept, now = manager.getPrimaryClip();
        kept = null;
        lent = false;
        if (!typed(now)) return;
        if (before != null) manager.setPrimaryClip(before);
        else manager.clearPrimaryClip();
    }

    void setText(String text) throws ReflectiveOperationException {
        ClipData clip = new ClipData(new ClipDescription("xdesx", new String[]{ClipDescription.MIMETYPE_TEXT_PLAIN}), new ClipData.Item(text));
        manager.setPrimaryClip(clip);
    }
}
