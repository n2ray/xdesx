package com.termux.x11;

import android.content.ComponentName;
import android.content.Context;
import android.media.session.MediaController;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.os.Handler;
import java.util.List;

/** Optional desktop transport. Only capability bits leave Android, never
 * artwork, song titles or session tokens. Callbacks run on the main thread. */
final class DesktopMedia {
    private static final int ACTIVE=1, PLAYING=2, PREV=4, NEXT=8, TOGGLE=16;
    private final MediaSessionManager manager;
    private final ComponentName listener;
    private final Context context;
    private final Handler main;
    private final Runnable changed;
    private boolean registered;
    private MediaController current;
    private int state;
    private final MediaSessionManager.OnActiveSessionsChangedListener sessions = this::select;
    private final MediaController.Callback callback = new MediaController.Callback() {
        @Override public void onPlaybackStateChanged(PlaybackState playback) {
            if (registered && current != null) publish(mask(playback));
        }
        @Override public void onSessionDestroyed() {
            if (registered) refresh();
        }
    };

    DesktopMedia(Context context, Handler main, Runnable changed) {
        this.context=context;
        this.main=main;
        this.changed=changed;
        manager=context.getSystemService(MediaSessionManager.class);
        listener=new ComponentName(context,NotifyService.class);
    }
    int state() { return state; }
    private void publish(int value) {
        if (state!=value) { state=value; changed.run(); }
    }
    private static int mask(PlaybackState p) {
        if (p==null) return 0;
        boolean playing=p.getState()==PlaybackState.STATE_PLAYING ||
                p.getState()==PlaybackState.STATE_BUFFERING;
        long actions=p.getActions();
        long toggle=PlaybackState.ACTION_PLAY_PAUSE |
                (playing ? PlaybackState.ACTION_PAUSE : PlaybackState.ACTION_PLAY);
        return ACTIVE | (playing?PLAYING:0) |
                ((actions & PlaybackState.ACTION_SKIP_TO_PREVIOUS)!=0?PREV:0) |
                ((actions & PlaybackState.ACTION_SKIP_TO_NEXT)!=0?NEXT:0) |
                ((actions & toggle)!=0?TOGGLE:0);
    }
    private void select(List<MediaController> list) {
        if (!registered) return;
        try {
            MediaController next=list==null || list.isEmpty()?null:list.get(0);
            if (current!=null && (next==null || !next.getSessionToken().equals(current.getSessionToken()))) {
                current.unregisterCallback(callback);
                current=null;
            }
            if (current==null && next!=null) {
                current=next;
                current.registerCallback(callback,main);
            }
            publish(current==null?0:mask(current.getPlaybackState()));
        } catch (SecurityException denied) { close(); publish(-1); }
    }
    void refresh() {
        if (manager==null || !NotifyCenter.accessGranted(context)) {
            close(); publish(-1); return;
        }
        try {
            if (!registered) {
                manager.addOnActiveSessionsChangedListener(sessions,listener,main);
                registered=true;
            }
            select(manager.getActiveSessions(listener));
        } catch (SecurityException denied) { close(); publish(-1); }
    }
    void control(String command) {
        if (current==null || state<=0) return;
        try {
            MediaController.TransportControls controls=current.getTransportControls();
            if ("music-prev".equals(command) && (state&PREV)!=0) controls.skipToPrevious();
            if ("music-next".equals(command) && (state&NEXT)!=0) controls.skipToNext();
            if ("music-toggle".equals(command) && (state&TOGGLE)!=0) {
                if ((state&PLAYING)!=0) controls.pause(); else controls.play();
            }
        } catch (SecurityException denied) { close(); publish(-1); }
    }
    void close() {
        if (registered) {
            registered=false;
            try { manager.removeOnActiveSessionsChangedListener(sessions); }
            catch (SecurityException ignored) { /* Access was revoked. */ }
        }
        if (current!=null) { current.unregisterCallback(callback); current=null; }
    }
}
