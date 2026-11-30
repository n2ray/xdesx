package com.termux.x11;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.RemoteException;
import android.util.Log;
import android.view.Display;

/** Keep the chosen angle per monitor. Journal Android's policy before taking ownership,
 * since Android may persist it even when the cable is pulled during a preview. */
final class HdmiRotation {
    private final SharedPreferences prefs;
    private Display screen;
    private String key;
    private IInjector service;
    private int pending = -1;

    HdmiRotation(Context c) {
        prefs = c.getSharedPreferences("xdesx_hdmi_rotation", Context.MODE_PRIVATE);
    }

    int attach(Display d, IInjector controller) {
        if (d == null || controller == null || !TargetDisplay.isReal(d)) { detach(); return -1; }
        if (screen != null && screen.getDisplayId() == d.getDisplayId() && service == controller) return angle();
        detach();
        try {
            String id = controller.displayUniqueId(d.getDisplayId());
            if (id == null || !id.startsWith("local:")) return -1;
            key = id;
            screen = d;
            service = controller;
            if (!restoreOriginal()) { detach(); return -1; }
            int saved = prefs.getInt(key+"/angle", -1);
            if (saved >= 0 && !apply(saved)) { detach(); return -1; }
            return angle();
        } catch (RemoteException e) {
            Log.w("XDesX","External rotation unavailable",e);
            detach();
            return -1;
        }
    }

    private String policy(String value) {
        if (screen == null || !screen.isValid()) return null;
        try { return service.hdmiRotationPolicy(screen.getDisplayId(),key,value); }
        catch (RemoteException | RuntimeException e) { Log.w("XDesX","External rotation policy",e); return null; }
    }

    private boolean restoreOriginal() {
        String original = prefs.getString(key+"/original",null);
        if (original == null) return true;
        if (!original.equals(policy(original))) return false;
        return prefs.edit().remove(key+"/original").commit();
    }

    private boolean apply(int angle) {
        if (angle < 0 || angle > 3 || screen == null) return false;
        if (!prefs.contains(key+"/original")) {
            String original = policy(null);
            if (original == null || !prefs.edit().putString(key+"/original",original).commit()) return false;
        }
        String requested = "enabled/lock "+angle;
        return requested.equals(policy(requested));
    }

    boolean preview(int value) {
        if (!apply(value)) { rollback(); return false; }
        pending = value;
        return true;
    }

    boolean keep(int value) {
        if (screen == null || value != pending || screen.getRotation() != value) return false;
        prefs.edit().putInt(key+"/angle",value).apply();
        pending = -1;
        return true;
    }

    int angle() { return screen == null ? -1 : pending >= 0 ? pending : screen.getRotation(); }

    void rollback() {
        pending = -1;
        if (screen == null) return;
        int saved = prefs.getInt(key+"/angle",-1);
        if (saved < 0 || !apply(saved)) restoreOriginal();
    }

    void detach() {
        if (screen != null) restoreOriginal();
        screen = null;
        service = null;
        key = null;
        pending = -1;
    }
}
