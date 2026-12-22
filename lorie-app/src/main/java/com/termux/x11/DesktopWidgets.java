package com.termux.x11;

import android.app.Activity;
import android.graphics.drawable.Drawable;
import java.nio.charset.StandardCharsets;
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
    private boolean listening, binding;
    // Provider IDs are unique across screens. Size and position remain keyed by ID.
    private volatile String board;
    void screen(String identity) {
        String next="screen-"+UUID.nameUUIDFromBytes(identity.getBytes(StandardCharsets.UTF_8));
        if(closed || next.equals(board))return;
        if(prefs.contains("ids")) {
            Set<String> old=new HashSet<>(prefs.getStringSet("ids",Collections.emptySet()));
            old.addAll(prefs.getStringSet(next,Collections.emptySet()));
            prefs.edit().putStringSet(next,old).remove("ids").apply();
        }
        board=next;
        refresh();
        status("screen");
    }
    private volatile boolean closed;
    // Preview requests are serialized and never block the menu server or Android UI.
    private final ThreadPoolExecutor catalogWorker=new ThreadPoolExecutor(0,1,6,TimeUnit.SECONDS,
        new ArrayBlockingQueue<>(4),r->new Thread(r,"widget-catalog"));
    private volatile Map<String,AppWidgetProviderInfo> providers=Collections.emptyMap();

    DesktopWidgets(Activity activity,FrameLayout root) {
        this.activity=activity;
        this.root=root;
        prefs=activity.getSharedPreferences("desktop-widgets-v1",Context.MODE_PRIVATE);
    }
    private void init() {
        if(host==null) {
            manager=AppWidgetManager.getInstance(activity);
            host=new AppWidgetHost(activity,HOST) {
                @Override public void stopListening() {
                    // Release the previous screen's views and pixel buffers, keeping its bound IDs.
                    try { super.stopListening(); }
                    finally { super.clearViews(); }
                }
                @Override protected AppWidgetHostView onCreateView(Context context,int id,AppWidgetProviderInfo info) {
                    return new ProviderView(context);
                }
                @Override public void onProvidersChanged() {
                    if(!closed) main.post(DesktopWidgets.this::refresh);
                }
            };
        }
    }
    private List<Integer> ids() { return ids(board); }
    private List<Integer> ids(String group) {
        if(group==null)return Collections.emptyList();
        List<Integer> result=new ArrayList<>();
        for(String id:prefs.getStringSet(group,Collections.emptySet())) {
            try { result.add(Integer.valueOf(id)); } catch(NumberFormatException ignored) {}
        }
        Collections.sort(result);
        return result;
    }
    private void save(String group,List<Integer> ids,int addedId) {
        prefs.edit().remove("pending").remove("provider").remove("pending-screen").putStringSet(group,toSet(ids)).apply();
        binding=false;
        if(group.equals(board)) {
            if(output==null || !listening)refresh();
            else attach(addedId);
        }
        status("ok");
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
        // Most providers already supply their display name in the query.
        // Do not open every package's resources just to populate the app list.
        String label=info.label;
        if(label==null || label.isEmpty())label=info.loadLabel(activity.getPackageManager());
        return label==null?info.provider.getPackageName():label;
    }
    private static String key(AppWidgetProviderInfo i) {
        return UUID.nameUUIDFromBytes(i.provider.flattenToString().getBytes(StandardCharsets.UTF_8))
            .toString().replace("-","");
    }
    private static String field(String s) {
        return s.replace('\n',' ').replace('\r',' ').replace('\t',' ').replace((char)0,' ');
    }
    private int[] bounds(AppWidgetProviderInfo i,boolean horizontal) {
        int base=span(horizontal?i.minWidth:i.minHeight);
        int axis=horizontal?AppWidgetProviderInfo.RESIZE_HORIZONTAL:AppWidgetProviderInfo.RESIZE_VERTICAL;
        if((i.resizeMode&axis)==0)return new int[]{base,base,base};
        int min=horizontal?i.minResizeWidth:i.minResizeHeight;
        int max=Build.VERSION.SDK_INT>=31?(horizontal?i.maxResizeWidth:i.maxResizeHeight):0;
        int limit=max<=0?6:(int)((max/activity.getResources().getDisplayMetrics().density+8)/80);
        return new int[]{base,min>0?Math.min(base,span(min)):base,Math.max(base,Math.min(6,limit))};
    }
    private int cells(int id,int[] bounds,boolean horizontal) {
        int value=prefs.getInt("size-"+id,0);
        if(value==0)return bounds[0];
        return Math.max(bounds[1],Math.min(bounds[2],horizontal?value/10:value%10));
    }
    private void row(StringBuilder out,int id,AppWidgetProviderInfo info) {
        if(info==null){
            out.append(id+"\t-\t-\t"+label(null)+"\t1\t1\t1\t1\t1\t1\n");
            return;
        }
        int[] x=bounds(info,true),y=bounds(info,false);
        String title;
        try { title=label(info); } catch(RuntimeException e) { title=info.provider.getShortClassName(); }
        out.append(id+"\t"+key(info)+"\t"+field(info.provider.getPackageName())+"\t"+field(title)
            +"\t"+cells(id,x,true)+"\t"+cells(id,y,false)+"\t"+x[1]+"\t"+x[2]+"\t"+y[1]+"\t"+y[2]+"\n");
    }
    private void catalog(OutputStream out) throws IOException {
        AppWidgetManager m=AppWidgetManager.getInstance(activity);
        Map<String,AppWidgetProviderInfo> found=new LinkedHashMap<>();
        StringBuilder text=new StringBuilder("v1\n");
        for(int id:ids())row(text,id,m.getAppWidgetInfo(id));
        for(AppWidgetProviderInfo i:m.getInstalledProviders()){
            if((i.widgetCategory&AppWidgetProviderInfo.WIDGET_CATEGORY_HOME_SCREEN)==0
                || (i.widgetFeatures&AppWidgetProviderInfo.WIDGET_FEATURE_HIDE_FROM_PICKER)!=0)continue;
            found.put(key(i),i);
            row(text,0,i);
        }
        providers=found;
        out.write(text.toString().getBytes(StandardCharsets.UTF_8));
    }
    private void preview(OutputStream out,String token) throws IOException {
        AppWidgetProviderInfo i=providers.get(token);
        if(i==null)return;
        if(i.previewImage==0)return;
        Drawable art=i.loadPreviewImage(activity,160);
        if(art==null)return; // GTK already has the installed application's icon.
        int w=Math.max(1,art.getIntrinsicWidth()),h=Math.max(1,art.getIntrinsicHeight());
        float scale=Math.min(320f/w,168f/h);
        Bitmap bmp=Bitmap.createBitmap(Math.max(1,Math.round(w*scale)),Math.max(1,Math.round(h*scale)),Bitmap.Config.ARGB_8888);
        try {
            art.setBounds(0,0,bmp.getWidth(),bmp.getHeight());
            art.draw(new Canvas(bmp));
            bmp.compress(Bitmap.CompressFormat.PNG,100,out);
        } finally {bmp.recycle();}
    }
    void query(String request,ParcelFileDescriptor fd) {
        try {
            catalogWorker.execute(()->{
                try(OutputStream out=new ParcelFileDescriptor.AutoCloseOutputStream(fd)){
                    if(closed)return;
                    if(request.equals("widgets-catalog"))catalog(out);
                    else preview(out,request.substring("widgets-preview-".length()));
                } catch(IOException | RuntimeException ignored) {} // the panel may have closed
            });
        } catch(RejectedExecutionException e){try{fd.close();}catch(IOException ignored){}}
    }
    private void status(String value) {
        File dir=new File(activity.getFilesDir(),"xd/run");
        if(!dir.isDirectory())return;
        try {
            File tmp=File.createTempFile("status-",".tmp",dir);
            try(FileOutputStream file=new FileOutputStream(tmp)){file.write(value.getBytes(StandardCharsets.US_ASCII));}
            if(!tmp.renameTo(new File(dir,"widgets-status")))tmp.delete();
        } catch(IOException ignored){}
    }
    void command(String[] cmd) {
        if(closed || activity.isFinishing())return;
        try{
            if(board==null){status("error");return;}
            if(cmd[1].equals("tap")){tap(cmd);return;}
            if(cmd[1].equals("scroll")){scroll(cmd);return;}
            init();
            List<Integer> ids=ids();
            if(cmd[1].equals("add")){
                if(binding){status("authorize");return;}
                AppWidgetProviderInfo info=providers.get(cmd[2]);
                if(info==null || ids.size()>=LIMIT){status("error");return;}
                binding=true;
                bind(info);
                return;
            }
            int id=Integer.parseInt(cmd[2]);
            if(!ids.contains(id)){status("error");return;}
            if(cmd[1].equals("remove")){
                host.deleteAppWidgetId(id);
                ids.remove(Integer.valueOf(id));
                prefs.edit().remove("size-"+id).apply();
                new File(activity.getFilesDir(),"xd/config/widget-"+id).delete();
                prefs.edit().putStringSet(board,toSet(ids)).apply();
                detach(id);
                if(ids.isEmpty())disconnect();
                else resetDesktop();
            }else if(cmd[1].equals("size")){
                AppWidgetProviderInfo info=manager.getAppWidgetInfo(id);
                if(info==null){status("error");return;}
                int x=Integer.parseInt(cmd[3]),y=Integer.parseInt(cmd[4]);
                int[] a=bounds(info,true),b=bounds(info,false);
                if(x<a[1]||x>a[2]||y<b[1]||y>b[2]){status("error");return;}
                if(x!=cells(id,a,true) || y!=cells(id,b,false)){
                    prefs.edit().putInt("size-"+id,x*10+y).apply();
                    if(listening) {
                        detach(id);
                        resetDesktop();
                        attach(id);
                    } else refresh();
                }
            }
            status("ok");
        }catch(RuntimeException e){if(cmd[1].equals("add"))binding=false;status("error");}
    }
    private Set<String> toSet(List<Integer> ids){
        Set<String> entries=new HashSet<>();
        for(int id:ids)entries.add(String.valueOf(id));
        return entries;
    }
    private void cancelPending() {
        int id=prefs.getInt("pending",-1);
        if(id<=0)return;
        try { host.deleteAppWidgetId(id); } catch(RuntimeException ignored) {}
        prefs.edit().remove("pending").remove("provider").remove("pending-screen").apply();
    }
    private void bind(AppWidgetProviderInfo info) {
        try {
            cancelPending();
            int id=host.allocateAppWidgetId();
            if(id<=0){binding=false;status("error");return;}
            prefs.edit().putInt("pending",id).putString("pending-screen",board).putString("provider",info.provider.flattenToString()).apply();
            if(manager.bindAppWidgetIdIfAllowed(id,info.provider))result(BIND,Activity.RESULT_OK);
            else { status("authorize"); activity.startActivityForResult(new Intent(AppWidgetManager.ACTION_APPWIDGET_BIND)
                .putExtra(AppWidgetManager.EXTRA_APPWIDGET_ID,id)
                .putExtra(AppWidgetManager.EXTRA_APPWIDGET_PROVIDER,info.provider)
                .putExtra(AppWidgetManager.EXTRA_APPWIDGET_PROVIDER_PROFILE,info.getProfile()),BIND); }
        } catch(RuntimeException e) { cancelPending();binding=false;status("error"); }
    }
    boolean result(int request,int result) {
        if(request!=BIND && request!=CONFIGURE)return false;
        int id=prefs.getInt("pending",-1);
        if(id<=0){binding=false;return true;}
        try {
            init();
            if(result!=Activity.RESULT_OK){cancelPending();binding=false;status("cancel");return true;}
            AppWidgetProviderInfo info=manager.getAppWidgetInfo(id);
            if(info==null || !info.provider.flattenToString().equals(prefs.getString("provider",""))){
                cancelPending();binding=false;status("error");return true;
            }
            if(request==BIND && info.configure!=null) {
                status("authorize");
                host.startAppWidgetConfigureActivityForResult(activity,id,0,CONFIGURE,null);
                return true;
            }
            // An authorization can return after a cable was unplugged.
            String group=prefs.getString("pending-screen",board);
            if(group==null){cancelPending();binding=false;status("error");return true;}
            List<Integer> ids=ids(group);
            if(!ids.contains(id))ids.add(id);
            save(group,ids,id);
        } catch(RuntimeException e) { cancelPending();binding=false;status("error"); }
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
        catalogWorker.shutdown();
        providers=Collections.emptyMap();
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
            for(int id:ids)attach(id);
        } catch(RuntimeException e){disconnect();unavailable();}
    }
    private void attach(int id) {
        try {
            AppWidgetProviderInfo info=manager.getAppWidgetInfo(id);
            if(info==null)return;
            Tile tile=new Tile(id,info);
            tiles.put(id,tile);
            root.addView(tile,new FrameLayout.LayoutParams(1,1));
            tile.changed();
        } catch(RuntimeException e){unavailable();}
    }
    private void detach(int id) {
        Tile old=tiles.remove(id);
        if(old!=null)root.removeView(old);
    }
    // Preserve the other providers' adapters and scroll offsets. The v1 desktop
    // needs a fresh inventory on deletion or resize, but not a host restart.
    private void resetDesktop() {
        if(output==null){requestConnection();return;}
        send(null,new byte[12],null);
        for(Tile tile:tiles.values())tile.changed();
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
    // Coordinates are normalized to the actual desktop tile. Deliver wheel
    // input, never a fake tap or swipe (which could open a message).
    private void scroll(String[] cmd) {
        if(cmd.length!=7)return;
        Tile tile=tiles.get(Integer.parseInt(cmd[2]));
        if(tile==null)return;
        int x=Integer.parseInt(cmd[3]),y=Integer.parseInt(cmd[4]),units=Integer.parseInt(cmd[6]);
        if(x<0 || y<0 || x>=10000 || y>=10000 || units<=0 || units>8000)return;
        float steps=units/1000f;
        if("down".equals(cmd[5]))steps=-steps;
        else if(!"up".equals(cmd[5]))return;
        if(wheel(tile.view,tile.width*x/10000f,tile.height*y/10000f,steps))tile.changed();
    }
    static boolean wheel(View view,float x,float y,float steps) {
        MotionEvent.PointerProperties pointer=new MotionEvent.PointerProperties();
        pointer.id=0;
        pointer.toolType=MotionEvent.TOOL_TYPE_MOUSE;
        MotionEvent.PointerCoords point=new MotionEvent.PointerCoords();
        point.x=x; point.y=y;
        point.setAxisValue(MotionEvent.AXIS_VSCROLL,steps);
        long now=SystemClock.uptimeMillis();
        MotionEvent event=MotionEvent.obtain(now,now,MotionEvent.ACTION_SCROLL,1,
            new MotionEvent.PointerProperties[]{pointer},new MotionEvent.PointerCoords[]{point},
            0,0,1f,1f,0,0,InputDevice.SOURCE_MOUSE,0);
        try {
            return view.dispatchGenericMotionEvent(event);
        } finally {event.recycle();}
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

    // Animated music widgets can deliver dozens of complete RemoteViews per second.
    // Coalesce before inflation too. Never retain a pending update after detachment.
    private final class ProviderView extends AppWidgetHostView {
        private RemoteViews latest;
        private long next;
        private final Runnable applyLatest=()->{
            RemoteViews v=latest;
            latest=null;
            if(v!=null && isAttachedToWindow())applyNow(v);
        };
        ProviderView(Context context){super(context);}
        private void applyNow(RemoteViews v) {
            next=SystemClock.uptimeMillis()+100;
            super.updateAppWidget(v);
        }
        @Override public void updateAppWidget(RemoteViews v) {
            if(v==null || !isAttachedToWindow() || SystemClock.uptimeMillis()>=next){
                if(latest!=null)main.removeCallbacks(applyLatest);
                latest=null;
                applyNow(v);
            } else {
                if(latest==null)main.postAtTime(applyLatest,next);
                latest=v;
            }
        }
        @Override protected void onDetachedFromWindow(){
            main.removeCallbacks(applyLatest);
            latest=null;
            super.onDetachedFromWindow();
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
            int w=cells(id,bounds(info,true),true)*80-8,h=cells(id,bounds(info,false),false)*80-8;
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
            // The provider renders into the desktop stream. A local decoration,
            // if present, still participates in the ordinary phone hierarchy.
            if (child == view) changed();
            else super.onDescendantInvalidated(child,target);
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
