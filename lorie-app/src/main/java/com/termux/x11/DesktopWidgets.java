package com.termux.x11;

import android.app.Activity;
import android.app.AlertDialog;
import android.appwidget.*;
import android.content.*;
import android.graphics.*;
import android.os.*;
import android.view.*;
import android.widget.*;
import com.termux.x11.app.R;
import java.io.*;
import java.nio.ByteBuffer;
import java.util.*;
import java.util.concurrent.*;

/** Android owns provider views, permissions and clicks. GTK owns desktop coordinates and stacking. */
final class DesktopWidgets {
    private static final int HOST=0x5844, BIND=741, CONFIGURE=742, LIMIT=12;
    private final Activity activity;
    private final FrameLayout root;
    private final SharedPreferences prefs;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final Map<Integer,Tile> tiles=new LinkedHashMap<>();
    private AppWidgetHost host;
    private AppWidgetManager manager;
    private ParcelFileDescriptor.AutoCloseOutputStream output;
    private ExecutorService writer;
    private boolean listening, closed;
    private AlertDialog dialog;

    DesktopWidgets(Activity activity,FrameLayout root) {
        this.activity=activity;
        this.root=root;
        prefs=activity.getSharedPreferences("desktop-widgets-v1",Context.MODE_PRIVATE);
    }
    private void init() {
        if(host==null) {
            manager=AppWidgetManager.getInstance(activity);
            host=new AppWidgetHost(activity,HOST) {
                @Override public void onProvidersChanged() {
                    if(!closed) main.post(DesktopWidgets.this::refresh);
                }
            };
        }
    }
    private List<Integer> ids() {
        List<Integer> result=new ArrayList<>();
        for(String id:prefs.getStringSet("ids",Collections.emptySet())) {
            try { result.add(Integer.valueOf(id)); } catch(NumberFormatException ignored) {}
        }
        Collections.sort(result);
        return result;
    }
    private void save(List<Integer> ids) {
        Set<String> entries=new HashSet<>();
        for(int id:ids)entries.add(String.valueOf(id));
        prefs.edit().remove("pending").remove("provider").putStringSet("ids",entries).apply();
        refresh();
    }
    // A controller can be recreated while the same X server and panel keep running.
    void requestConnection() {
        if(closed || output!=null || ids().isEmpty())return;
        try {
            File dir=new File(activity.getFilesDir(),"xd/run");
            if(!dir.isDirectory())return; // panel also connects at startup
            File tmp=File.createTempFile("widget-",".tmp",dir);
            if(!tmp.renameTo(new File(dir,"widgets-ready")))tmp.delete();
        } catch(IOException e) { unavailable(); }
    }
    private void unavailable() {
        if(!closed)Toast.makeText(activity,R.string.widget_unavailable,Toast.LENGTH_SHORT).show();
    }
    private String label(AppWidgetProviderInfo info) {
        if(info==null)return activity.getString(R.string.widget_missing);
        String label=info.loadLabel(activity.getPackageManager());
        return label==null?info.provider.getPackageName():label;
    }
    void manage() {
        if(closed || activity.isFinishing() || (dialog!=null && dialog.isShowing()))return;
        try {
            init();
            List<Integer> ids=ids();
            if(ids.isEmpty()){pick();return;}
            List<String> rows=new ArrayList<>();
            for(int id:ids)rows.add(label(manager.getAppWidgetInfo(id)));
            AlertDialog.Builder ui=new AlertDialog.Builder(activity).setTitle(R.string.widget_title)
                .setItems(rows.toArray(new String[0]),(d,index)->remove(ids.get(index),rows.get(index)))
                .setNegativeButton(android.R.string.cancel,null);
            if(ids.size()<LIMIT)ui.setPositiveButton(R.string.widget_add,(d,i)->pick());
            dialog=ui.show();
        } catch(RuntimeException e) { unavailable(); }
    }
    private void remove(int id,String name) {
        dialog=new AlertDialog.Builder(activity).setTitle(name).setMessage(R.string.widget_remove_confirm)
            .setNegativeButton(android.R.string.cancel,null)
            .setPositiveButton(R.string.widget_remove,(d,i)->{
                try {
                    host.deleteAppWidgetId(id);
                    List<Integer> ids=ids();
                    ids.remove(Integer.valueOf(id));
                    save(ids);
                } catch(RuntimeException e){unavailable();}
            }).show();
    }
    private void pick() {
        try {
            List<AppWidgetProviderInfo> items=new ArrayList<>(manager.getInstalledProviders());
            items.removeIf(i->(i.widgetCategory&AppWidgetProviderInfo.WIDGET_CATEGORY_HOME_SCREEN)==0
                || (i.widgetFeatures&AppWidgetProviderInfo.WIDGET_FEATURE_HIDE_FROM_PICKER)!=0);
            Map<AppWidgetProviderInfo,String> names=new HashMap<>();
            for(AppWidgetProviderInfo info:items)names.put(info,label(info));
            items.sort(Comparator.comparing(names::get,String.CASE_INSENSITIVE_ORDER));
            if(items.isEmpty()){unavailable();return;}
            String[] rows=new String[items.size()];
            for(int i=0;i<rows.length;i++){
                AppWidgetProviderInfo info=items.get(i);
                rows[i]=names.get(info)+"   "+span(info.minWidth)+" × "+span(info.minHeight);
            }
            dialog=new AlertDialog.Builder(activity).setTitle(R.string.widget_add)
                .setItems(rows,(d,i)->bind(items.get(i))).setNegativeButton(android.R.string.cancel,null).show();
        } catch(RuntimeException e) { unavailable(); }
    }
    private void cancelPending() {
        int id=prefs.getInt("pending",-1);
        if(id<=0)return;
        try { host.deleteAppWidgetId(id); } catch(RuntimeException ignored) {}
        prefs.edit().remove("pending").remove("provider").apply();
    }
    private void bind(AppWidgetProviderInfo info) {
        try {
            cancelPending();
            int id=host.allocateAppWidgetId();
            if(id<=0){unavailable();return;}
            prefs.edit().putInt("pending",id).putString("provider",info.provider.flattenToString()).apply();
            if(manager.bindAppWidgetIdIfAllowed(id,info.provider))result(BIND,Activity.RESULT_OK);
            else activity.startActivityForResult(new Intent(AppWidgetManager.ACTION_APPWIDGET_BIND)
                .putExtra(AppWidgetManager.EXTRA_APPWIDGET_ID,id)
                .putExtra(AppWidgetManager.EXTRA_APPWIDGET_PROVIDER,info.provider)
                .putExtra(AppWidgetManager.EXTRA_APPWIDGET_PROVIDER_PROFILE,info.getProfile()),BIND);
        } catch(RuntimeException e) { cancelPending();unavailable(); }
    }
    boolean result(int request,int result) {
        if(request!=BIND && request!=CONFIGURE)return false;
        int id=prefs.getInt("pending",-1);
        if(id<=0)return true;
        try {
            init();
            if(result!=Activity.RESULT_OK){cancelPending();return true;}
            AppWidgetProviderInfo info=manager.getAppWidgetInfo(id);
            if(info==null || !info.provider.flattenToString().equals(prefs.getString("provider",""))){
                cancelPending();unavailable();return true;
            }
            if(request==BIND && info.configure!=null) {
                host.startAppWidgetConfigureActivityForResult(activity,id,0,CONFIGURE,null);
                return true;
            }
            List<Integer> ids=ids();
            if(!ids.contains(id))ids.add(id);
            save(ids);
        } catch(RuntimeException e) { cancelPending();unavailable(); }
        return true;
    }

    // Only the app's same-UID panel can open this stream. No image files or screen capture.
    void connect(ParcelFileDescriptor fd) {
        main.post(()->{
            disconnect();
            output=new ParcelFileDescriptor.AutoCloseOutputStream(fd);
            if(closed || ids().isEmpty()){disconnect();return;}
            Looper.myQueue().addOnFileDescriptorEventListener(fd.getFileDescriptor(),
                MessageQueue.OnFileDescriptorEventListener.EVENT_INPUT,(file,events)->{
                    if(output!=null && file==fd.getFileDescriptor())disconnect();
                    return 0;
                });
            refresh();
        });
    }
    private void clearViews() {
        if(listening) {
            try {host.stopListening();} catch(RuntimeException ignored){}
            listening=false;
        }
        for(Tile tile:tiles.values())root.removeView(tile);
        tiles.clear();
    }
    private void disconnect() {
        clearViews();
        if(output!=null) {
            try {
                Looper.myQueue().removeOnFileDescriptorEventListener(output.getFD());
                output.close();
            } catch(IOException ignored){}
            output=null;
        }
        if(writer!=null){writer.shutdownNow();writer=null;}
    }
    void close() {
        closed=true;
        if(dialog!=null)dialog.dismiss();
        disconnect();
    }
    private void refresh() {
        if(closed)return;
        List<Integer> ids=ids();
        if(ids.isEmpty()){disconnect();return;}
        if(output==null){requestConnection();return;}
        clearViews();
        try {
            init();
            if(writer==null)writer=Executors.newSingleThreadExecutor();
            send(null,new byte[12],null); // reset the desktop list, keep saved grid positions
            host.startListening();
            listening=true;
            for(int id:ids) {
                AppWidgetProviderInfo info=manager.getAppWidgetInfo(id);
                if(info==null)continue; // a package may be temporarily unavailable
                try {
                    Tile tile=new Tile(id,info);
                    tiles.put(id,tile);
                    root.addView(tile,new FrameLayout.LayoutParams(1,1));
                    tile.changed();
                } catch(RuntimeException e){unavailable();}
            }
        } catch(RuntimeException e){disconnect();unavailable();}
    }
    private void send(Tile tile,byte[] header,byte[] pixels) {
        OutputStream stream=output;
        writer.execute(()->{
            try {
                stream.write(header);
                if(pixels!=null)stream.write(pixels);
                if(tile!=null)main.post(tile::sent);
            } catch(IOException e) {main.post(()->{if(stream==output)disconnect();});}
        });
    }
    private int span(int px) {
        return Math.max(1,Math.min(6,(int)Math.ceil((px/activity.getResources().getDisplayMetrics().density+8)/80)));
    }
    void tap(String[] cmd) {
        if(cmd.length!=5 || cmd[2].length()>10)return;
        long id=Long.parseLong(cmd[2]);
        if(id>Integer.MAX_VALUE)return;
        Tile tile=tiles.get((int)id);
        if(tile==null)return;
        float x=tile.width*Integer.parseInt(cmd[3])/10000f,y=tile.height*Integer.parseInt(cmd[4])/10000f;
        long now=SystemClock.uptimeMillis();
        for(int action:new int[]{MotionEvent.ACTION_DOWN,MotionEvent.ACTION_UP}) {
            MotionEvent event=MotionEvent.obtain(now,now,action,x,y,0);
            try {tile.view.dispatchTouchEvent(event);} catch(RuntimeException e){unavailable();}
            finally {event.recycle();}
        }
    }

    // Keep the actual host view attached for RemoteViews, collection adapters and clocks.
    // The phone never paints it. A provider invalidation sends only this tile, with
    // at most one write in flight. Desktop movement does not re-render Android views.
    private final class Tile extends FrameLayout {
        final int id,width,height;
        final AppWidgetHostView view;
        final Bitmap frame;
        final byte[] header;
        final ByteBuffer pixels;
        boolean queued,busy,dirty;
        long nextFrame;
        Tile(int id,AppWidgetProviderInfo info) {
            super(activity);
            this.id=id;
            int w=span(info.minWidth)*80-8,h=span(info.minHeight)*80-8;
            float density=getResources().getDisplayMetrics().density;
            width=Math.round(w*density);height=Math.round(h*density);
            frame=Bitmap.createBitmap(w*2,h*2,Bitmap.Config.ARGB_8888);
            header=ByteBuffer.allocate(12).putInt(id).putInt(frame.getWidth()).putInt(frame.getHeight()).array();
            pixels=ByteBuffer.allocate(frame.getByteCount());
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
            setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
            view=host.createView(activity,id,info);
            view.updateAppWidgetSize(null,w,h,w,h);
            addView(view,new FrameLayout.LayoutParams(width,height));
        }
        @Override protected void dispatchDraw(Canvas canvas) {}
        @Override protected void onLayout(boolean changed,int l,int t,int r,int b) {
            boolean updated=changed || view.isLayoutRequested();
            super.onLayout(changed,l,t,r,b);
            if(updated)changed();
        }
        @Override public void onDescendantInvalidated(View child,View target) {
            changed();
        }
        void changed() {
            dirty=true;
            if(queued || busy || tiles.get(id)!=this)return;
            queued=true;
            // Coalesce rapidly animating providers without a repeating timer.
            main.postAtTime(this::render,Math.max(nextFrame,SystemClock.uptimeMillis()));
        }
        void sent() {
            busy=false;
            if(dirty)changed();
        }
        void render() {
            queued=false;
            if(tiles.get(id)!=this || closed)return;
            dirty=false;
            nextFrame=SystemClock.uptimeMillis()+100;
            try {
                if(view.isLayoutRequested() || view.getWidth()!=width || view.getHeight()!=height) {
                    view.measure(MeasureSpec.makeMeasureSpec(width,MeasureSpec.EXACTLY),
                        MeasureSpec.makeMeasureSpec(height,MeasureSpec.EXACTLY));
                    view.layout(0,0,width,height);
                }
                frame.eraseColor(Color.TRANSPARENT);
                Canvas canvas=new Canvas(frame);
                canvas.scale((float)frame.getWidth()/width,(float)frame.getHeight()/height);
                view.draw(canvas);
                pixels.rewind();
                frame.copyPixelsToBuffer(pixels);
                busy=true;
                send(this,header,pixels.array());
            } catch(RuntimeException e){unavailable();}
        }
    }
}
