package com.termux.x11;

import android.graphics.PixelFormat;
import android.hardware.HardwareBuffer;
import android.hardware.SyncFence;
import android.media.Image;
import android.media.ImageReader;
import android.os.*;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import com.termux.x11.screenshare.ScreenShareActivity;
import java.io.*;
import java.time.Duration;
import java.util.concurrent.atomic.AtomicReference;

/** A window owns one virtual display. Both ends sleep while there is no damage or input. */
final class XdesxWindow {
    private static final AtomicReference<XdesxWindow> focused = new AtomicReference<>();
    static XdesxWindow focused() { return focused.get(); }
    private volatile boolean xGrab;
    boolean ownsAndroidEditor() { return !mac() && !nativeFullscreen && !minimized && !stopped && !xGrab; }
    private void editorFocus(boolean active) {
        boolean changed=active ? focused.getAndSet(this)!=this : focused.compareAndSet(this,null);
        boolean grabbed=xGrab;
        xGrab=false;
        if (changed || grabbed) syncHost();
    }
    private void syncHost() { ((XdesxApp)context.getApplicationContext()).syncEditorHost(); }
    int displayId() { return display; }
    private final android.content.Context context;
    private final ICmdEntryInterface server;
    private final IInjector injector;
    private final String key, component, hostId;
    private final Runnable finished, requestFullscreen;
    private final HandlerThread frames = new HandlerThread("xdesx-frames");
    private volatile ParcelFileDescriptor control;
    private volatile boolean stopped;
    private volatile ImageReader reader;
    private volatile int display = -1;
    private volatile boolean nativeFullscreen, minimized;
    private int task=-1, densityTarget=-1;
    private volatile boolean hdmiFirst;
    boolean awaitingHdmi() { return hdmiFirst; }
    private boolean awaitingMap;
    private synchronized void showReturnWindow() {
        if (!awaitingMap || stopped) return;
        try {
            sendAspect(-1,0); // Reveal the previously unmapped X window.
            awaitingMap=false;
        } catch (Exception e) { Log.w("XDesX","show return window",e); stop(); }
    }
    void cancelInitialFullscreen() {
        if (!hdmiFirst) return;
        hdmiFirst=false;
        if (mac()) { showReturnWindow(); XdesxMacActivity.openOnDisplay(key,display); }
        else stop();
    }
    boolean mac() { return component.endsWith("/"+XdesxMacActivity.class.getName()); }
    String label() { return mac()?"Mac":chrome()?"Chrome":context.getString(com.termux.x11.app.R.string.xu_application); }
    boolean chrome() { return component.startsWith("com.android.chrome/"); }
    boolean matchesNotification(String pkg, int user) {
        if (mac() || stopped || !component.startsWith(pkg+"/")) return false;
        int at=component.lastIndexOf('@');
        return at<0 ? user==android.os.Process.myUserHandle().hashCode() : component.substring(at+1).equals(Integer.toString(user));
    }
    boolean notificationReady() {
        return !stopped && !nativeFullscreen && !minimized && !hdmiFirst && display>0 && reader!=null;
    }
    static final int OPEN_FAILED=-1, WAIT_FOR_TASK=0, OPEN_SENT=1;
    synchronized int sendNotification(android.app.PendingIntent contentIntent) throws RemoteException {
        return notificationReady() ? injector.openXdesxNotification(display,contentIntent) : OPEN_FAILED;
    }
    boolean fullscreen() { return nativeFullscreen; }
    synchronized boolean toggle(int external,android.graphics.Bitmap cursor,int hotspot,int width,int height) throws RemoteException {
        if (stopped || display<0) return false;
        boolean enter=!nativeFullscreen;
        // GFN queries the display associated with its original UI process again
        // after migration when choosing the streaming profile for a new game.
        boolean syncGameMode=!hdmiFirst && component.startsWith("com.nvidia.geforcenow/") && reader!=null;
        boolean didMove=false;
        try {
            if (enter && !mac()) {
                densityTarget=external;
                int[] seen=logical(width,height);
                android.graphics.Point output=new android.graphics.Point(width,height);
                android.graphics.Point size=HdmiScale.enterSize(context,injector,external,output,new android.graphics.Point(seen[0],seen[1]));
                fullscreenDpiRatio=size.equals(output)?1f:(float)size.y/output.y;
                HdmiScale.enter(context,injector,external,Math.round(dpi*fullscreenDpiRatio));
                width=size.x;
                height=size.y;
            }
            if (syncGameMode) {
                int sourceWidth=enter?width:reader.getWidth(), sourceHeight=enter?height:reader.getHeight();
                injector.resizeVirtualDisplay(display,sourceWidth,sourceHeight,dpi,reader.getSurface());
                Log.i("XDesX","GFN source mode "+display+" "+sourceWidth+"x"+sourceHeight+" enter="+enter);
            }
            boolean launch=enter && hdmiFirst && !mac();
            if (launch) tabletStart(width,height);
            int moved=launch?injector.startXdesxFullscreen(display,external,component,cursor,hotspot,width,height):
                    injector.moveXdesxTask(display,external,component.split("/",2)[0],task,enter,cursor,hotspot,width,height);
            if (moved<0) return false;
            task=moved;
            nativeFullscreen=enter;
            syncHost();
            didMove=true;
            if (!enter) showReturnWindow();
            if (hdmiFirst) {
                hdmiFirst=false;
                if (mac()) XdesxMacActivity.openOnDisplay(key,external);
                else watchTask();
            }
            Log.i("XDesX","task "+task+" "+display+" <-> "+external+" fullscreen="+enter);
            return true;
        } finally {
            try {
                if (syncGameMode && !didMove)
                    injector.resizeVirtualDisplay(display,enter?reader.getWidth():width,enter?reader.getHeight():height,dpi,reader.getSurface());
            } finally {
                if (enter!=didMove) restoreDensity();
            }
        }
    }
    synchronized void outputRemoved(int removed) {
        if (!nativeFullscreen) return;
        boolean restored=false;
        try { restored=injector.recoverDetachedFullscreen(display,removed); }
        catch (RemoteException e) { Log.w("XDesX","return detached fullscreen task",e); }
        nativeFullscreen=false;
        restoreDensity();
        if (restored) showReturnWindow();
        else stop(); // The system may have destroyed the fullscreen task with its display.
        syncHost();
    }
    private synchronized void restoreDensity() {
        if (densityTarget>0) {
            HdmiScale.restore(context,injector,densityTarget);
            densityTarget=-1;
        }
    }
    XdesxWindow(android.content.Context context,ICmdEntryInterface s,IInjector i,String k,String c,Runnable fs,Runnable f) {
        this.context=context; server=s; injector=i; key=k;
        hdmiFirst=c.startsWith("hdmi:");
        awaitingMap=hdmiFirst;
        if (hdmiFirst) c=c.substring(5);
        int marker=c.indexOf('#');
        component=marker<0?c:c.substring(0,marker);
        hostId=marker<0?null:c.substring(marker+1); requestFullscreen=fs; finished=f;
    }
    private int effectiveDpi(int desktop) {
        calibrateWechat=false;
        if (mac()) return desktop;
        int slash=component.indexOf('/'),profile=component.lastIndexOf('@');
        if (slash<=0) return desktop;
        String id=component.substring(0,slash)+(profile>slash?component.substring(profile):"");
        File path=new File(context.getFilesDir(),"xd/config/android-dpi/"+id);
        if (!path.isFile()) return desktop;
        try {
            String[] fields=new String(java.nio.file.Files.readAllBytes(path.toPath()),java.nio.charset.StandardCharsets.US_ASCII).trim().split("\\s+");
            int value=Integer.parseInt(fields[0]);
            int percent=fields.length>1 ? Integer.parseInt(fields[1]) : 100;
            if(percent<50 || percent>150)percent=100;
            calibrateWechat=fields.length>2 && fields[2].equals("1");
            return Math.round((value>=96 && value<=640?value:desktop)*percent/100f);
        } catch (IOException | NumberFormatException ignored) { return desktop; }
    }
    void start() {
        frames.start();
        if(mac())XdesxMacActivity.cursorWindows.put(key,this);
        new Thread(this::run,"xdesx-window").start();
    }
    void stop() {
        stopped=true;
        ParcelFileDescriptor fd=control;
        if (fd!=null) try { Os.shutdown(fd.getFileDescriptor(),OsConstants.SHUT_RDWR); } catch(Exception ignored) {}
    }
    private void run() {
        try (ParcelFileDescriptor fd=server.xdesxSocket(key);
             DataInputStream in=new DataInputStream(new ParcelFileDescriptor.AutoCloseInputStream(fd))) {
            control=fd;
            sendAspect(0,0); // No aspect hint for Android app windows.
            while (!stopped) {
                int op=in.readInt(), x=in.readInt(), y=in.readInt();
                if (op==8 && !mac()) setMinimized(x!=0);
                if (op==7 || (op==10 && !nativeFullscreen)) requestFullscreen.run();
                if (op==1) resize(x,y);
                if (display<0) continue;
                synchronized (injector) {
                    if (op==9) {
                        editorFocus(x!=0);
                        if (mac() && x==0) ScreenShareActivity.releaseInput(display);
                        injector.xdesxWindowFocus(display,x!=0);
                        continue;
                    }
                    if (op==11) {
                        xGrab=x!=0;
                        if (focused.get()==this) syncHost();
                        continue;
                    }
                    if (nativeFullscreen) continue;
                    if (op==4 || op==5) {
                        int scan=x & 0xffff;
                        if (!mac() || !ScreenShareActivity.sendKeysym(display,scan,y,op==4)) {
                            int source=op==4 ? DesktopInput.keyboardForScan(scan) : -1;
                            injector.xdesxWindowInput(display,reader.getWidth(),reader.getHeight(),op,x,source);
                        }
                    } else if (op==12 || op==13) {
                        if (!mac() || !ScreenShareActivity.windowPointer(display,op,x,y))
                            injector.xdesxWindowInput(display,reader.getWidth(),reader.getHeight(),op,x,y);
                    } else if (op==6 || (op>=17 && op<=23) || (op>=33 && op<=39)) {
                        // Keep the X editor selected for phone input. Android receives ACTION_DOWN
                        // on the target display and handles pointer focus itself. The Mac viewer
                        // consumes the click here, so it still needs explicit display focus.
                        if (op==17) {
                            editorFocus(true);
                            if (mac()) injector.xdesxWindowFocus(display,true);
                        }
                        if (!mac() || !ScreenShareActivity.windowPointer(display,op,x,y))
                            injector.xdesxWindowInput(display,reader.getWidth(),reader.getHeight(),op,x,y);
                    }
                }
            }
        } catch (EOFException ignored) {
        } catch (Exception e) { Log.e("XDesX","window "+component,e); }
        finally {
            editorFocus(false);
            stopped=true; control=null;
            restoreDensity();
            if (mac()) { XdesxMacActivity.cursorWindows.remove(key,this); XdesxMacActivity.closeWindow(key); }
            if (display>=0) try { injector.releaseXdesxDisplay(display); } catch(Exception ignored) {}
            frames.quitSafely();
            try { frames.join(); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
            if (reader!=null) reader.close();
            finished.run();
        }
    }
    private synchronized void setMinimized(boolean value) throws RemoteException {
        if (value==minimized || display<0 || reader==null || nativeFullscreen) return;
        injector.setVirtualDisplaySurface(display,value?null:reader.getSurface());
        minimized=value;
        if (value) {
            editorFocus(false);
            injector.xdesxWindowFocus(display,false);
        }
    }
    private boolean calibrateWechat;
    private volatile boolean restartingWechat;
    private float fullscreenDpiRatio=1;
    private int dpi=160;
    synchronized void density(int value) {
        int next=effectiveDpi(value);
        if (stopped || dpi==next) return;
        if (reader==null || display<0) { dpi=next; return; }
        try {
            injector.resizeVirtualDisplay(display,reader.getWidth(),reader.getHeight(),next,minimized?null:reader.getSurface());
            if (nativeFullscreen && densityTarget>0) HdmiScale.enter(context,injector,densityTarget,Math.round(next*fullscreenDpiRatio));
            dpi=next;
            applyLogical(reader.getWidth(),reader.getHeight());
        }
        catch (RemoteException e) { Log.w("XDesX","window density",e); }
    }
    /**
     * What the app sees for a window of w x h pixels: {width, height, dpi}. Some apps pick their tablet layout from the
     * display's pixel size alone. Size and density grow together, so the interface keeps the size the user chose and
     * the system scales the picture into the window.
     */
    private int[] logical(int w,int h) {
        // WeChat (8.0.80, measured after a reboot): it picks phone or tablet once per process, from the display it
        // starts on: tablet (panes 30:70) from 2250 px of height in landscape, at any density; 2000 gives 50:50, 1900
        // the phone layout. A tablet process then keeps two panes down to 1650 px, a phone process never shows them.
        int need=tabletRule() && w*3>=h*4 ? 2250 : 0;
        if (h>=need || (long)need*need*w/h>16777216L) return new int[]{w,h,dpi};
        return new int[]{Math.round((float)w*need/h),need,Math.round((float)dpi*need/h)};
    }
    private static final String WECHAT="com.tencent.mm/com.tencent.mm.ui.LauncherUI";

    private String launchWechat(int w,int h,boolean restart) throws RemoteException {
        // A 400dp phone viewport gives WeChat's width-based avatars about 48dp.
        int startupWidth=calibrateWechat ? Math.max(200,Math.round(400f*dpi/160)) : w;
        try {
            return injector.startWechatSized(display,startupWidth,Math.max(h,startupWidth),dpi,restart);
        } finally {
            applyLogical(w,h);
        }
    }

    synchronized boolean restartWechat(java.util.function.Consumer<String> report) {
        if (!component.equals(WECHAT) || !notificationReady() || reader.getWidth()>reader.getHeight() || restartingWechat) return false;
        restartingWechat=true;
        new Thread(() -> {
            String error=null;
            try {
                synchronized (this) {
                    if (!stopped && !nativeFullscreen && reader!=null)
                        error=launchWechat(reader.getWidth(),reader.getHeight(),true);
                }
            } catch (RemoteException | RuntimeException e) { error=e.toString(); }
            finally { restartingWechat=false; }
            if(error!=null)report.accept(error);
        },"xdesx-wechat-size").start();
        return true;
    }
    private boolean tabletRule() { return component.startsWith("com.tencent.mm/"); }
    /** Before starting the app on a display of w x h: see logical() and IInjector.xdesxTabletStart. */
    private void tabletStart(int w,int h) throws RemoteException {
        if (tabletRule() && w*3>=h*4 && component.indexOf('@')<0) injector.xdesxTabletStart(component.split("/",2)[0]);
    }
    private void applyLogical(int w,int h) throws RemoteException {
        if (!tabletRule() || display<0) return;
        int[] seen=logical(w,h);
        injector.xdesxWindowLogical(display,seen[0],seen[1],seen[2]);
    }
    private synchronized void resize(int w,int h) throws Exception {
        if (w<=0 || h<=0 || (long)w*h>16777216) throw new IOException("invalid window dimensions");
        ImageReader next=ImageReader.newInstance(w,h,PixelFormat.RGBA_8888,3,HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE);
        try {
            if (display<0) {
                Log.i("XDesX",(hdmiFirst?"reserved return window ":"first mapped content ")+component+" "+w+"x"+h);
                display=injector.createVirtualDisplay("XDesX "+component,w,h,dpi,next.getSurface(),0);
                applyLogical(w,h); // before the app starts, so it starts in the layout it will keep
                if (mac()) {
                    android.app.ActivityOptions options=android.app.ActivityOptions.makeBasic();
                    options.setLaunchDisplayId(display);
                    android.content.Intent intent=new android.content.Intent(context,XdesxMacActivity.class);
                    intent.putExtra("host",hostId).putExtra("window",key).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK |
                        android.content.Intent.FLAG_ACTIVITY_MULTIPLE_TASK | android.content.Intent.FLAG_ACTIVITY_NO_ANIMATION);
                    if (hdmiFirst) {
                        XdesxMacActivity.prepareFullscreen(key,requestFullscreen);
                        intent.putExtra("hdmi_first",true);
                    }
                    context.startActivity(intent,options.toBundle());
                } else if (!hdmiFirst) {
                    tabletStart(w,h);
                    String failure=component.equals(WECHAT) && calibrateWechat && w<=h ? launchWechat(w,h,false) : injector.startApp(component,display);
                    if (failure!=null) throw new IOException(failure);
                }
                if (!hdmiFirst || mac()) watchTask();
            } else {
                injector.resizeVirtualDisplay(display,w,h,dpi,minimized?null:next.getSurface());
                Log.i("XDesX","committed resize "+w+"x"+h);
                applyLogical(w,h);
            }
        } catch(Exception e) { next.close(); throw e; }
        ImageReader old=reader;
        reader=next;
        Handler handler=new Handler(frames.getLooper());
        if (old!=null) { old.setOnImageAvailableListener(null,null); handler.post(old::close); }
        next.setOnImageAvailableListener(this::frame,handler);
        handler.post(() -> frame(next));
        if (old==null && hdmiFirst && !mac()) requestFullscreen.run();
    }
    private void watchTask() throws RemoteException {
        injector.watchXdesxWindow(display,new IXdesxWindowListener.Stub() {
            public void taskEnded(int fullscreenTask) {
                if (restartingWechat) return;
                synchronized (XdesxWindow.this) { if (nativeFullscreen ? task==fullscreenTask : fullscreenTask<0) stop(); }
            }
        });
    }
    private synchronized void sendAspect(int width,int height) throws android.system.ErrnoException, java.io.InterruptedIOException {
        byte[] hint=java.nio.ByteBuffer.allocate(8).putInt(width).putInt(height).array();
        int sent=0;
        while(sent<hint.length)sent+=Os.write(control.getFileDescriptor(),hint,sent,hint.length-sent);
    }

    void pictureCursor(android.graphics.Bitmap bitmap,int hotX,int hotY,android.graphics.Rect picture){
        if(stopped)return;
        android.os.Looper loop=frames.getLooper();
        if(loop==null)return;
        new Handler(loop).post(()->{
            if(stopped)return;
            int w=bitmap==null?0:bitmap.getWidth(), h=bitmap==null?0:bitmap.getHeight();
            if(w>512 || h>512)return;
            // A separate connection keeps cursor data out of the input and frame streams.
            try(ParcelFileDescriptor fd=server.xdesxSocket(key)){
                if(fd==null)return;
                try(DataOutputStream out=new DataOutputStream(new BufferedOutputStream(
                        new ParcelFileDescriptor.AutoCloseOutputStream(fd)))){
                    out.writeInt(0);out.writeInt(32+4*w*h);
                    out.writeInt(picture.left);out.writeInt(picture.top);
                    out.writeInt(picture.right);out.writeInt(picture.bottom);
                    out.writeInt(w);out.writeInt(h);out.writeInt(hotX);out.writeInt(hotY);
                    if(bitmap!=null){
                        int[] pixels=new int[w*h];
                        bitmap.getPixels(pixels,0,w,0,0,w,h);
                        for(int argb:pixels){
                            int a=argb>>>24;
                            int r=(((argb>>>16)&255)*a+127)/255;
                            int g=(((argb>>>8)&255)*a+127)/255;
                            int b=((argb&255)*a+127)/255;
                            out.writeInt((a<<24)|(r<<16)|(g<<8)|b);
                        }
                    }
                }
            }catch(Exception e){if(!stopped)Log.w("XDesX","Mac window cursor",e);}
        });
    }

    private boolean logged;
    private void frame(ImageReader src) {
        if (stopped || src!=reader) return;
        try (Image image=src.acquireLatestImage()) {
            if (image==null || nativeFullscreen || minimized) return;
            try (HardwareBuffer buffer=image.getHardwareBuffer(); SyncFence fence=image.getFence()) {
                if (fence.isValid() && !fence.await(Duration.ofSeconds(1))) { stop(); return; }
                server.xdesxFrame(key,buffer);
                if (!logged) { logged=true; Log.i("XDesX","imported "+component+" "+buffer.getWidth()+"x"+buffer.getHeight()); }
            }
        } catch(Exception e) {
            if (!stopped && src==reader) {
                Log.e("XDesX","frame "+component,e);
                stop();
            }
        }
    }
}
