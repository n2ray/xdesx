package com.termux.x11;

import android.app.Activity;
import android.appwidget.*;
import android.content.*;
import android.net.*;
import android.os.*;
import android.util.Log;
import android.view.*;
import android.widget.*;
import com.termux.x11.app.R;
import java.io.*;
import java.lang.ref.WeakReference;
import java.util.*;
import java.util.concurrent.ConcurrentHashMap;

// Standalone test APK. Exercise the real Android host, a list provider and a draining desktop socket.
public class WidgetQA extends Activity {
    private static final String TAG="WidgetQA";
    private final Handler ui=new Handler(Looper.getMainLooper());
    private final Set<Integer> ids=new HashSet<>();
    private final Set<Integer> rendered=ConcurrentHashMap.newKeySet();
    private final List<WeakReference<View>> old=new ArrayList<>();
    private DesktopWidgets host;
    private FrameLayout root;
    private int damage;
    private volatile int frames;

    public static class Lists extends AppWidgetProvider {
        @Override public void onUpdate(Context c,AppWidgetManager manager,int[] ids){
            for(int id:ids){
                RemoteViews v=new RemoteViews(c.getPackageName(),R.layout.tile);
                RemoteViews.RemoteCollectionItems.Builder items=new RemoteViews.RemoteCollectionItems.Builder();
                for(int i=0;i<60;i++){
                    RemoteViews row=new RemoteViews(c.getPackageName(),R.layout.row);
                    row.setTextViewText(R.id.row,"Row "+i);
                    items.addItem(i,row);
                }
                v.setRemoteAdapter(R.id.tile,items.build());
                manager.updateAppWidget(id,v);
            }
        }
    }

    @Override public void onCreate(Bundle b){
        super.onCreate(b);
        root=new FrameLayout(this){
            @Override public void onDescendantInvalidated(View child,View target){
                damage++;
                super.onDescendantInvalidated(child,target);
            }
        };
        setContentView(root);
        host=new DesktopWidgets(this,root);
        ui.postDelayed(this::start,900);
    }

    private void start(){
        ComponentName provider=new ComponentName(this,Lists.class);
        AppWidgetHost owner=new AppWidgetHost(this,0x5844);
        SharedPreferences.Editor store=getSharedPreferences("desktop-widgets-v1",0).edit();
        Set<String> legacy=new HashSet<>();
        for(int i=0;i<12;i++){
            int id=owner.allocateAppWidgetId();
            require(AppWidgetManager.getInstance(this).bindAppWidgetIdIfAllowed(id,provider),"bind");
            ids.add(id);
            legacy.add(String.valueOf(id));
            store.putInt("size-"+id,66);
        }
        store.putStringSet("ids",legacy).apply();
        load(false,0);
    }

    private void load(boolean restored,int attempt){
        if(attempt==0){
            rendered.clear();
            host.screen("monitor");
            new Thread(this::readFrames).start();
        }
        if(!rendered.equals(ids) || root.getChildCount()!=ids.size() || firstList()==null){
            require(attempt<100,"views="+root.getChildCount()+" rendered="+rendered.size()+" frames="+frames);
            ui.postDelayed(()->load(restored,attempt+1),200);
            return;
        }
        Log.i(TAG,"mounted="+rendered.size()+" frames="+frames+" pssKB="+Debug.getPss());
        for(int i=0;i<root.getChildCount();i++)old.add(new WeakReference<>(root.getChildAt(i)));
        if(restored){
            host.close();
            ui.postDelayed(()->checkReleased(true,0),1000);
        } else {
            ui.postDelayed(this::invalidateList,1500);
        }
    }

    private ListView firstList(){
        // AppWidgetHostView is a separate view ID namespace.
        return ((ViewGroup)root.getChildAt(0)).getChildAt(0).findViewById(R.id.tile);
    }

    private void invalidateList(){
        ListView list=firstList();
        require(list!=null && list.getChildCount()>0,"list not inflated");
        int before=frames, phoneDamage=damage;
        list.invalidate();
        require(damage==phoneDamage,"offscreen invalidation reached phone");
        ui.postDelayed(()->{
            require(frames>before,"no desktop redraw");
            host.screen("phone-portrait");
            ui.postDelayed(()->checkReleased(false,0),1000);
        },1200);
    }

    private void checkReleased(boolean closed,int attempt){
        require(root.getChildCount()==0,"still attached");
        System.gc();
        System.runFinalization();
        System.gc();
        long remaining=old.stream().filter(r->r.get()!=null).count();
        if(remaining>0){
            require(attempt<15,"retained "+remaining+" tiles");
            ui.postDelayed(()->checkReleased(closed,attempt+1),500);
            return;
        }
        Log.i(TAG,"released="+old.size()+" pssKB="+Debug.getPss());
        old.clear();
        if(!closed)load(true,0);
        else Log.i(TAG,"PASS widgets");
    }

    private static void require(boolean ok,String message){
        if(!ok)throw new AssertionError(message);
    }

    private void readFrames(){
        String name="WidgetQA-"+System.nanoTime();
        try(LocalServerSocket server=new LocalServerSocket(name); LocalSocket client=new LocalSocket()){
            client.connect(new LocalSocketAddress(name));
            try(LocalSocket peer=server.accept()){
                host.connect(ParcelFileDescriptor.dup(peer.getFileDescriptor()));
            }
            DataInputStream in=new DataInputStream(client.getInputStream());
            byte[] buf=new byte[65536];
            while(true){
                int id=in.readInt(),w=in.readInt(),h=in.readInt();
                if(id==0)continue;
                require(w==944 && h==944,"incorrect 6x6 frame size");
                for(int left=w*h*4;left>0;){
                    int n=Math.min(left,buf.length);
                    in.readFully(buf,0,n);
                    left-=n;
                }
                rendered.add(id);
                frames++;
            }
        }catch(EOFException end){
            // The desktop disconnects on an empty screen and on close.
        }catch(IOException e){throw new AssertionError(e);}
    }
}
