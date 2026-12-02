package com.termux.x11;

import android.content.Context;
import android.graphics.Point;
import android.content.SharedPreferences;
import android.os.RemoteException;
import android.util.Log;

/** Journal the previous HDMI override before changing it, including across a detach or crash. */
final class HdmiScale {
    private static SharedPreferences journal(Context c) {
        return c.getSharedPreferences("xdesx_hdmi_scale", Context.MODE_PRIVATE);
    }

    static synchronized void enter(Context c,IInjector service,int display,int dpi) throws RemoteException {
        if (display<=0 || dpi<=0) return;
        String id=service.displayUniqueId(display);
        if (id==null || !restoreDensity(c,service,display)) return;
        int old=service.xdesxHdmiDensity(display,id,-1,-1);
        int physical=service.displayDefaultDensity(display);
        if (old<=0 || physical<=0 || old==dpi) return;
        SharedPreferences prefs=journal(c);
        if (!prefs.edit().putInt(id,old==physical?0:old).putInt(id+".applied",dpi).commit()) return;
        if (service.xdesxHdmiDensity(display,id,old,dpi)!=dpi) restoreDensity(c,service,display);
    }

    // The size journal is separate from the density's, so changing the density cannot discard a pending size restore.
    private static Point point(String text,int at) {
        String[] v=text.split(",");
        return v.length==4 ? new Point(Integer.parseInt(v[at]),Integer.parseInt(v[at+1])) : null;
    }

    /** Gives the HDMI display the logical size `target` while a window's task is fullscreen on it. Returns the size in effect. */
    static synchronized Point enterSize(Context c,IInjector service,int display,Point output,Point target) throws RemoteException {
        String id=service.displayUniqueId(display);
        if (id==null || !restoreSize(c,service,display,id) || target.equals(output)) return output;
        if (!output.equals(service.xdesxHdmiSize(display,id,null,null))) return output;
        if (!journal(c).edit().putString(id+".size",output.x+","+output.y+","+target.x+","+target.y).commit()) return output;
        Point actual=service.xdesxHdmiSize(display,id,output,target);
        if (!target.equals(actual)) restoreSize(c,service,display,id);
        return actual!=null ? actual : output;
    }

    private static boolean restoreSize(Context c,IInjector service,int display,String id) throws RemoteException {
        SharedPreferences prefs=journal(c);
        String key=id+".size", saved=prefs.getString(key,null);
        if (saved==null) return true;
        Point original=point(saved,0), applied=point(saved,2);
        if (original==null || applied==null) return prefs.edit().remove(key).commit();
        Point actual=service.xdesxHdmiSize(display,id,applied,original);
        return actual!=null && !applied.equals(actual) && prefs.edit().remove(key).commit();
    }

    static synchronized boolean restore(Context c,IInjector service,int display) {
        boolean density=restoreDensity(c,service,display);
        if (display<=0 || journal(c).getAll().isEmpty()) return density;
        try {
            String id=service.displayUniqueId(display);
            return id!=null && restoreSize(c,service,display,id) && density;
        } catch (RemoteException | RuntimeException e) {
            Log.w("XDesX","HDMI size restore deferred",e);
            return false;
        }
    }

    private static synchronized boolean restoreDensity(Context c,IInjector service,int display) {
        if (display<=0) return false;
        SharedPreferences prefs=journal(c);
        if (prefs.getAll().isEmpty()) return true;
        try {
            String id=service.displayUniqueId(display);
            if (id==null) return false;
            if (!prefs.contains(id)) return true;
            int old=prefs.getInt(id,0), applied=prefs.getInt(id+".applied",-1);
            int now=service.xdesxHdmiDensity(display,id,applied,old);
            if (now<=0 || now==applied) return false;
            return prefs.edit().remove(id).remove(id+".applied").commit();
        } catch (RemoteException | RuntimeException e) {
            Log.w("XDesX","HDMI density restore deferred",e);
            return false;
        }
    }
}
