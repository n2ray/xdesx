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

/** A window owns one virtual display. Both ends sleep while there is no damage or input. */
final class XdesxWindow {
    private static final WindowInputState.Editors<XdesxWindow> focused = new WindowInputState.Editors<>();
    private final WindowInputState input = new WindowInputState();
    static XdesxWindow focused() { return focused.get(); }
    private volatile boolean xGrab;
    private boolean keyboardLent; // the window thread only
    private volatile boolean loginEditor;
    private final Object loginTarget=new Object();
    // Only the main thread touches the Android view. The window thread can revoke its focus.
    private android.widget.EditText loginField;
    private volatile Object loginFocus=new Object();
    Object loginFocus() { return loginFocus; }
    android.widget.EditText loginField() { return loginEditor && !stopped ? loginField : null; }
    void clearLoginField(android.widget.EditText field) {
        if (loginField==field) loginField(null);
    }
    void loginField(android.widget.EditText field) {
        loginField=field;
        loginFocus=new Object();
        syncHost();
    }
    boolean loginEditor() { return loginEditor; }
    boolean androidEditor() { return !mac() || loginEditor; }
    Object phoneTarget() { return loginEditor ? loginTarget : this; }
    boolean ownsAndroidEditor() { return focused.get()==this && androidEditor() && !nativeFullscreen && !minimized && !stopped && !xGrab; }

    // The local login form and the remote Mac share a display, never an input route.
    boolean loginEditor(boolean active) {
        if (injector==null) return false;
        synchronized (injector) {
            if (!mac() || display<0 || stopped) return false;
            if (loginEditor==active) return true;
            if (active) loginEditor=true; // block even a queued desktop key during the Binder call
            try {
                if (!injector.xdesxMacLoginEditor(display,active)) {
                    loginEditor=!active;
                    return false;
                }
            } catch (RemoteException | RuntimeException e) {
                loginEditor=!active;
                Log.w("Xdesx","change Mac login editor",e);
                return false;
            }
            input.clear();
            loginEditor=active;
        }
        syncHost();
        return true;
    }
    private boolean editorFocus(int high,int low) {
        boolean changed;
        if (high!=0) {
            if (stopped || !focused.acquire(this,high,low)) return false;
            changed=true;
        } else {
            if (loginEditor) loginFocus=new Object();
            changed=focused.release(this);
            input.clear(); // The injector releases the old target on blur.
            if (!androidEditor() && display>=0) ScreenShareActivity.releaseInput(display);
        }
        boolean grabbed=xGrab;
        xGrab=false;
        if (changed || grabbed) syncHost();
        return true;
    }
    private void syncHost() {
        XdesxApp app=(XdesxApp)context.getApplicationContext();
        app.syncEditorHost();
        new Handler(Looper.getMainLooper()).post(()->{
            if (app.desktopController!=null) app.desktopController.windowFocusChanged();
        });
    }
    int displayId() { return display; }
    private final android.content.Context context;
    private final ICmdEntryInterface server;
    private final IInjector injector;
    private final String key, component, hostId;
    private final Runnable finished, requestFullscreen;
    private final HandlerThread frames = new HandlerThread("xdesx-frames");
    private volatile ParcelFileDescriptor control;
    private volatile int proxyCookie;
    private DirectWindow direct;
    private final long traceStart=DesktopExperiment.trace() ? SystemClock.elapsedRealtimeNanos() : 0;
    private int staleSizes;
    private boolean firstSizedImage;
    private void stage(String event) {
        if (traceStart!=0) Log.i("Xdesx","window trace display="+display+" kind="+(mac()?"mac":"app")+
                " event="+event+" elapsed_us="+((SystemClock.elapsedRealtimeNanos()-traceStart)/1000));
    }
    private volatile boolean stopped;
    private volatile ImageReader reader;
    private volatile int display = -1;
    private volatile boolean nativeFullscreen, minimized, returning;
    private int task=-1, densityTarget=-1;
    private volatile boolean hdmiFirst;
    boolean awaitingHdmi() { return hdmiFirst; }
    private int returnWidth,returnHeight;
    private synchronized void showReturnWindow() {
        if (stopped || control==null) return;
        if (returnWidth!=0) {
            try { resize(returnWidth,returnHeight); }
            catch (Exception e) { Log.w("Xdesx","return window size",e); }
            returnWidth=returnHeight=0;
        }
        try {
            sendAspect(-1,0); // Map an HDMI-first task or reactivate an existing proxy.
        } catch (Exception e) { Log.w("Xdesx","show return window",e); stop(); }
    }
    void cancelInitialFullscreen() {
        if (!hdmiFirst) return;
        hdmiFirst=false;
        if (mac()) { showReturnWindow(); XdesxMacActivity.openOnDisplay(key,display); }
        else stop();
    }
    boolean mac() { return component.endsWith("/"+XdesxMacActivity.class.getName()); }
    /** "Mac" is this app's own viewer activity, not an application of the guest; every Android app is "Application". */
    String label() { return mac()?"Mac":context.getString(com.termux.x11.app.R.string.xu_application); }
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
    /** What the app's own display reports: the size the window is drawn at. */
    private void drawnSize(int width,int height) {
        try {
            injector.resizeVirtualDisplay(display,width,height,dpi,reader.getSurface());
            Log.i("Xdesx","app display "+display+" "+width+"x"+height);
        } catch (RemoteException e) { Log.w("Xdesx","app display size",e); }
    }
    synchronized boolean toggle(int external,android.graphics.Bitmap cursor,int hotspot,int width,int height) throws RemoteException {
        if (stopped || display<0) return false;
        boolean enter=!nativeFullscreen;
        // An app asks the display it was started on how big it is - to lay out, and for a stream to pick its
        // resolution - long after the start, so while the app is drawn fullscreen on another display its own says
        // the size it is drawn at, and the window's again on the way back.
        // Not the Mac viewer: it goes by its view. HyperOS plays the resize and the move as one transition, with a
        // screenshot that flashed on the phone.
        boolean syncSize=!hdmiFirst && reader!=null && !mac();
        boolean didMove=false;
        if (!enter && direct!=null) returning=true;
        try {
            if (enter && minimized) setMinimized(false);
            if (enter && !mac()) {
                densityTarget=external;
                HdmiScale.enter(context,injector,external,fullscreenDpi()); // a no-op on the phone desktop's virtual display
            }
            if (syncSize) drawnSize(enter?width:reader.getWidth(),enter?height:reader.getHeight());
            boolean launch=enter && hdmiFirst && !mac();
            int moved=launch?injector.startXdesxFullscreen(display,external,component,cursor,hotspot,width,height):
                    injector.moveXdesxTask(display,external,component.split("/",2)[0],task,enter,cursor,hotspot,width,height);
            if (moved<0) return false;
            if(launch) started();
            task=moved;
            nativeFullscreen=enter;
            if (enter) synchronized (injector) { input.clear(); }
            syncHost();
            didMove=true;
            if (!enter) showReturnWindow();
            if (hdmiFirst) {
                hdmiFirst=false;
                if (mac()) XdesxMacActivity.openOnDisplay(key,external);
                else watchTask();
            }
            Log.i("Xdesx","task "+task+" "+display+" <-> "+external+" fullscreen="+enter);
            return true;
        } finally {
            if (syncSize && !didMove) drawnSize(enter?reader.getWidth():width,enter?reader.getHeight():height); // what is drawn again
            if (enter!=didMove) restoreDensity();
            if (!enter) finishReturn();
        }
    }
    synchronized void outputRemoved(int removed) {
        if (!nativeFullscreen) return;
        boolean restored=false;
        if (direct!=null) returning=true;
        if (!hdmiFirst && reader!=null) drawnSize(reader.getWidth(),reader.getHeight()); // the task returns to a window, as toggle's syncSize
        try { restored=injector.recoverDetachedFullscreen(display,removed); }
        catch (RemoteException e) { Log.w("Xdesx","return detached fullscreen task",e); }
        nativeFullscreen=false;
        restoreDensity();
        if (restored) showReturnWindow();
        else stop(); // The system may have destroyed the fullscreen task with its display.
        finishReturn();
        syncHost();
    }
    // The replacement surface may have posted its only frame during the
    // Binder call, while the window still appeared hidden to the frame loop.
    private void finishReturn() {
        if (!returning) return;
        returning=false;
        if (stopped || nativeFullscreen || minimized) return;
        Looper looper=frames.getLooper();
        if (looper!=null) new Handler(looper).post(() -> {
            ImageReader current=reader;
            if (current!=null) frame(current);
        });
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
        boolean windowed=c.startsWith("win:"); // An explicit Mac startup item overrides the general preference.
        if (hdmiFirst || windowed) c=c.substring(c.indexOf(':')+1);
        int marker=c.indexOf('#');
        component=marker<0?c:c.substring(0,marker);
        hostId=marker<0?null:c.substring(marker+1); requestFullscreen=fs; finished=f;
        // Move the Mac task before login. Reuse the native fullscreen path and
        // its fallback to the X proxy if the target display cannot take it.
        if (mac() && !windowed && com.termux.x11.screenshare.MacPerformance.read(context).direct) hdmiFirst=true;
    }
    Runnable onStarted;
    private void started(){
        if(onStarted!=null){onStarted.run();onStarted=null;}
    }
    String sizeIdentity(){
        int slash=component.indexOf('/'),at=component.lastIndexOf('@');
        return slash<0?"":component.substring(0,slash)+(at>slash?component.substring(at):"");
    }
    private int effectiveDpi(int desktop) { return mac() ? desktop : appDpi(context,component,desktop); }
    /** The density of an app's window: the desktop's, or the size the user set for this app. */
    static int appDpi(android.content.Context context,String component,int desktop) {
        int slash=component.indexOf('/'),profile=component.lastIndexOf('@');
        String id=slash<0?component:component.substring(0,slash)+(profile>slash?component.substring(profile):"");
        File path=new File(context.getFilesDir(),"xd/config/android-dpi/"+id);
        if (!path.isFile()) return desktop;
        try {
            String[] fields=new String(java.nio.file.Files.readAllBytes(path.toPath()),java.nio.charset.StandardCharsets.US_ASCII).trim().split("\\s+");
            int value=Integer.parseInt(fields[0]);
            int percent=fields.length>1 ? Integer.parseInt(fields[1]) : 100;
            if(percent<50 || percent>150)percent=100;
            return Math.round((value>=96 && value<=640?value:desktop)*percent/100f);
        } catch (IOException | NumberFormatException ignored) { return desktop; }
    }
    void start() {
        frames.start();
        if (DesktopExperiment.direct() && Build.VERSION.SDK_INT>=36)
            direct=new DirectWindow(new Handler(frames.getLooper()),this::replay,this::frame);
        stage("start");
        if(mac())XdesxMacActivity.cursorWindows.put(key,this);
        new Thread(this::run,"xdesx-window").start();
    }
    void stop() {
        stopped=true;
        ParcelFileDescriptor fd=control;
        if (fd!=null) try { Os.shutdown(fd.getFileDescriptor(),OsConstants.SHUT_RDWR); } catch(Exception ignored) {}
    }
    private void sendKey(int op,int packet,int symbol) throws RemoteException {
        int scan=packet & 0xffff;
        if (mac() && ScreenShareActivity.sendKeysym(display,scan,symbol,op==4)) return;
        int source=op==4 ? DesktopInput.keyboardForScan(scan) : -1;
        injector.xdesxWindowInput(display,reader.getWidth(),reader.getHeight(),op,packet,source);
    }

    private void run() {
        try (ParcelFileDescriptor fd=server.xdesxSocket(key);
             DataInputStream in=new DataInputStream(new ParcelFileDescriptor.AutoCloseInputStream(fd))) {
            control=fd;
            sendAspect(0,direct==null ? 0 : -14); // Optional cookie request, no aspect hint.
            while (!stopped) {
                int op=in.readInt(), x=in.readInt(), y=in.readInt();
                if (op==0) { // WM_DELETE_WINDOW: publish shutdown before closing control releases the frame socket.
                    stopped=true;
                    break;
                }
                if (op==14) { proxyCookie=x; continue; }
                if (op==15) { cpuFrames=x!=0; continue; }
                if (op==8 && !mac()) setMinimized(x!=0);
                if (op==7 || (op==10 && !nativeFullscreen)) requestFullscreen.run();
                if (op==1) resize(x,y);
                if (display<0) continue;
                synchronized (injector) {
                    if (op==9) {
                        if (editorFocus(x,y)) injector.xdesxWindowFocus(display,x!=0);
                        continue;
                    }
                    if (op==11) {
                        xGrab=x!=0;
                        if (xGrab) keyboardLent=loginEditor || y==0;
                        if (xGrab && loginEditor) loginFocus=new Object();
                        if (focused.get()==this) {
                            if (xGrab && !nativeFullscreen && !minimized)
                                input.releaseKeys((packet,symbol) -> sendKey(5,packet,symbol));
                            // NotifyGrab/Ungrab has no matching normal focus event. The keyboard is X's
                            // meanwhile: the window list of Alt+Tab. Not for a mouse drag (y): it needs no keys, and
                            // each hand-over moves Android's focus away and back.
                            if (keyboardLent && androidEditor() && !nativeFullscreen && !minimized)
                                injector.xdesxWindowFocus(display,!xGrab);
                            syncHost();
                        }
                        continue;
                    }
                    if (nativeFullscreen || minimized || stopped) continue;
                    if (op==4 || op==5) {
                        if (!loginEditor && !xGrab && focused.get()==this && input.key(x,y,op==4)) sendKey(op,x,y);
                    } else if (op==12 || op==13) {
                        if (androidEditor() || !ScreenShareActivity.windowPointer(display,op,x,y))
                            injector.xdesxWindowInput(display,reader.getWidth(),reader.getHeight(),op,x,y);
                    } else if (op==6 || (op>=17 && op<=23) || (op>=33 && op<=39)) {
                        // Only an X focus event may change the editor. A delayed click
                        // can arrive after another window already took the keyboard.
                        if (op==17 && mac() && !xGrab && focused.get()==this) injector.xdesxWindowFocus(display,true);
                        if (androidEditor() || !ScreenShareActivity.windowPointer(display,op,x,y))
                            injector.xdesxWindowInput(display,reader.getWidth(),reader.getHeight(),op,x,y);
                    }
                }
            }
        } catch (EOFException e) {
            if (!stopped) Log.e("Xdesx","unexpected X control EOF "+component,e);
        } catch (Exception e) { Log.e("Xdesx","window "+component,e); }
        finally {
            stopped=true; control=null;
            synchronized (injector) { editorFocus(0,0); }
            restoreDensity();
            if (mac()) { XdesxMacActivity.cursorWindows.remove(key,this); XdesxMacActivity.closeWindow(key); }
            if (display>=0) try { injector.releaseXdesxDisplay(display); } catch(Exception ignored) {}
            frames.quitSafely();
            try { frames.join(); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
            if (stream!=null) try { stream.close(); } catch (IOException ignored) {}
            for (ImageReader old:retired) closeReader(old);
            if (reader!=null) {
                reader.setOnImageAvailableListener(null,null);
                closeReader(reader);
            }
            if (direct!=null) direct.stop(display);
            finished.run();
        }
    }
    private synchronized void setMinimized(boolean value) throws RemoteException {
        if (value==minimized || display<0 || reader==null || nativeFullscreen) return;
        if (!value && direct!=null) returning=true;
        try {
            injector.setVirtualDisplaySurface(display,value?null:reader.getSurface());
            minimized=value;
        } finally {
            if (!value) finishReturn();
        }
        if (value) {
            synchronized (injector) {
                editorFocus(0,0);
                injector.xdesxWindowFocus(display,false);
            }
        } else if (focused.get()==this) syncHost();
    }
    // The window's density is in X pixels; render is the % of the screen's pixels that are X pixels.
    private volatile int dpi=160, render=100;
    /** Its density fullscreen on a screen: the window's in screen pixels, so its dp size is the X desktop's
     *  (screen pixels x render / UI): 160 x UI / render, with the app's own android-dpi override carried along. */
    int fullscreenDpi() { return fullscreenDpi(dpi,render); }
    private static int fullscreenDpi(int dpi,int render) { return Math.round(dpi*100f/Math.max(1,render)); }
    synchronized void density(int value,int render) {
        int next=effectiveDpi(value);
        if (stopped || (dpi==next && this.render==render)) return;
        if (reader==null || display<0) { dpi=next; this.render=render; return; }
        try {
            if (dpi!=next && !nativeFullscreen) injector.resizeVirtualDisplay(display,reader.getWidth(),reader.getHeight(),next,minimized?null:reader.getSurface());
            if (nativeFullscreen && densityTarget>0) HdmiScale.enter(context,injector,densityTarget,fullscreenDpi(next,render));
            dpi=next;
            this.render=render;
        }
        catch (RemoteException e) { Log.w("Xdesx","window density",e); }
    }
    private static final long FIRST_FRAME_TIMEOUT_MS=1500;

    private void closeReader(ImageReader source) {
        // A paused or minimised window can retain a frame even after a resize
        // retires its reader. Release that reference before Android invalidates it.
        if (hiddenReader==source && hiddenImage!=null) {
            hiddenImage.close();
            hiddenImage=null;
            hiddenReader=null;
            hiddenReplay=false;
        }
        if (direct!=null) direct.closeWhenReleased(source);
        else source.close();
    }

    private boolean cpuFrames;
    private ImageReader openReader(int w,int h,Handler handler) {
        long usage=HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE;
        if (cpuFrames) usage|=HardwareBuffer.USAGE_CPU_READ_OFTEN;
        ImageReader next=ImageReader.newInstance(w,h,PixelFormat.RGBA_8888,5,usage);
        next.setOnImageAvailableListener(this::frame,handler);
        return next;
    }

    private synchronized void resize(int w,int h) throws Exception {
        if (w<=0 || h<=0 || w>32767 || h>32767 || (long)w*h>16777216) throw new IOException("invalid window dimensions");
        // A work-area change may move/resize the background proxy while the
        // task itself occupies a different display. Only the last size matters.
        if (nativeFullscreen) { returnWidth=w; returnHeight=h; return; }
        if (reader!=null && reader.getWidth()==w && reader.getHeight()==h) return;
        Handler handler=new Handler(frames.getLooper());
        ImageReader old=reader;
        ImageReader next=openReader(w,h,handler);
        // Start draining before the display or the task can produce a frame.
        // On resize the old reader still owns the live stream until the IPC succeeds.
        if (old==null) reader=next;
        try {
            if (display<0) {
                Log.i("Xdesx",(hdmiFirst?"reserved return window ":"first mapped content ")+component+" "+w+"x"+h);
                // Keep default composition unless explicitly testing a Mac window.
                // Some HyperOS builds delivered only ~12 fps at a requested 60.
                boolean request=mac() && Build.VERSION.SDK_INT>=34 &&
                        com.termux.x11.screenshare.MacPerformance.read(context).window;
                String name=AppDisplay.WINDOW_PREFIX+component;
                if (request) {
                    try {
                        display=injector.createVirtualDisplay(name,w,h,dpi,next.getSurface(),120);
                    } catch (IllegalStateException | IllegalArgumentException unsupported) {
                        Log.w("Xdesx","Mac window rate rejected, using system default");
                    }
                }
                if (display<0) display=injector.createVirtualDisplay(name,w,h,dpi,next.getSurface(),0);
                stage("display-ready");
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
                    String failure=injector.startApp(component,display);
                    if (failure!=null) throw new IOException(failure);
                    started();
                }
                stage(hdmiFirst ? "reserved" : "launch-requested");
                if (!hdmiFirst || mac()) watchTask();
            } else {
                injector.resizeVirtualDisplay(display,w,h,dpi,minimized?null:next.getSurface());
                Log.i("Xdesx","committed resize "+w+"x"+h);
            }
        } catch(Exception e) {
            // The first reader is already live. run() joins the frame thread
            // and closes it after releasing the display, even on launch failure.
            if (old!=null) next.close();
            throw e;
        }
        if (old!=null) {
            reader=next;
            old.setOnImageAvailableListener(null,null);
            handler.post(() -> {
                // Closing an ImageReader also releases its acquired images. X may
                // still be sampling the previous frame for its resize background.
                // streamReader alone only identifies the import table. A failed
                // send can switch that table without leaving a frame to ack.
                if (old==shownReader || (sent!=null && old==streamReader)) retired.add(old);
                else closeReader(old);
            });
        }
        handler.post(() -> frame(next));
        if (old==null && !hdmiFirst) handler.postDelayed(() -> checkFirstFrame(next,handler),FIRST_FRAME_TIMEOUT_MS);
        if (old==null && hdmiFirst && !mac()) requestFullscreen.run();
    }

    // Frame thread, once per launch. Do not disturb a static picture, an
    // outstanding GPU fence, or any reader superseded by a resize.
    private void checkFirstFrame(ImageReader expected,Handler handler) {
        if (stopped || reader!=expected || firstFrameSent || nativeFullscreen || minimized) return;
        if (refreshPaused) {
            deferredFirstFrame=expected;
            return;
        }
        // A callback may be queued behind this check. Never hold the window
        // lock while waiting for a GPU fence or sending a buffer to X.
        frame(expected);
        ImageReader fresh=rebindEmptyReader(expected,handler);
        if (fresh!=null) frame(fresh);
    }

    private synchronized ImageReader rebindEmptyReader(ImageReader expected,Handler handler) {
        if (stopped || reader!=expected || firstFrameSent || sent!=null || hiddenImage!=null ||
                refreshPaused || nativeFullscreen || minimized || display<0) return null;
        stage("no-first-frame");
        ImageReader fresh=null;
        try {
            fresh=openReader(expected.getWidth(),expected.getHeight(),handler);
            injector.setVirtualDisplaySurface(display,fresh.getSurface());
        } catch (RemoteException | RuntimeException e) {
            if (fresh!=null) fresh.close();
            Log.w("Xdesx","no initial window frame, could not rebind display "+display,e);
            return null;
        }
        reader=fresh;
        expected.setOnImageAvailableListener(null,null);
        closeReader(expected);
        Log.w("Xdesx","no initial window frame, rebound surface on display "+display);
        return fresh;
    }
    private void watchTask() throws RemoteException {
        injector.watchXdesxWindow(display,new IXdesxWindowListener.Stub() {
            public void taskEnded(int fullscreenTask) {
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
            }catch(Exception e){if(!stopped)Log.w("Xdesx","Mac window cursor",e);}
        });
    }

    private volatile boolean refreshPaused;
    // Accessed on the frame thread. Keeping one image lets a static window show its
    // newest contents on return even if the producer never submits another frame.
    private Image hiddenImage;
    private ImageReader hiddenReader, deferredFirstFrame;
    private boolean hiddenReplay;

    void setRefreshPaused(boolean paused) {
        if (refreshPaused==paused) return;
        refreshPaused=paused;
        android.os.Looper looper=paused?null:frames.getLooper();
        if (looper==null) return;
        Handler handler=new Handler(looper);
        handler.post(() -> {
            if (refreshPaused || stopped || reader==null) return;
            frame(reader);
            ImageReader expected=deferredFirstFrame;
            deferredFirstFrame=null;
            if (expected==reader && !firstFrameSent)
                handler.postDelayed(() -> checkFirstFrame(expected,handler),FIRST_FRAME_TIMEOUT_MS);
        });
    }

    // The frame stream to the window's X client (frames thread). The client imports each buffer once, by id,
    // and acks a frame once X's GPU is done with everything up to it: the image shown before may be reused
    // then, the one just shown stays held so X can draw it again on Expose. One frame is in flight at a time.
    private ParcelFileDescriptor stream;
    private ImageReader streamReader,shownReader;
    // At most the displayed and the in-flight reader, owned by the frame thread.
    private final java.util.Set<ImageReader> retired=new java.util.HashSet<>();
    private final java.util.Set<Long> imported=new java.util.HashSet<>();
    private final byte[] ackByte=new byte[1];
    private long latestImport;
    private MemoryPressure.Tier trimAfterAck;
    private Image shown, sent;
    private boolean sentMatches, shownMatches;
    private static native int sendBuffer(HardwareBuffer buffer,int fd);
    private static native long bufferId(HardwareBuffer buffer);

    private void write(int... words) throws Exception {
        java.nio.ByteBuffer bytes=java.nio.ByteBuffer.allocate(4*words.length);
        for (int word:words) bytes.putInt(word);
        byte[] data=bytes.array();
        for (int done=0; done<data.length; ) done+=Os.write(stream.getFileDescriptor(),data,done,data.length-done);
    }

    boolean trimMemory(MemoryPressure.Tier tier) {
        if (stopped || reader==null || !MemoryPressure.trimWindow(tier,minimized || refreshPaused || nativeFullscreen))
            return false;
        Looper looper=frames.getLooper();
        return looper!=null && new Handler(looper).post(()->trimOnFrames(tier));
    }

    // On the frame thread, behind the GPU fence. The proxy also holds imported pixmaps.
    // Keep the shown id for Expose. Never close acquired, queued or direct-window images.
    private void trimOnFrames(MemoryPressure.Tier tier) {
        ImageReader current=reader;
        if (stopped || current==null || !MemoryPressure.trimWindow(tier,minimized || refreshPaused || nativeFullscreen))
            return;
        if (sent!=null) {
            if (trimAfterAck==null || trimAfterAck.ordinal()<tier.ordinal()) trimAfterAck=tier;
            return;
        }
        try {
            if (imported.size()>1) {
                if (ackByte[0]!=2 || latestImport==0 || !imported.contains(latestImport)) return;
                write(4,0,0,(int)(latestImport>>>32),(int)latestImport);
                imported.clear();
                imported.add(latestImport);
            }
            current.discardFreeBuffers();
            for (ImageReader old : retired) old.discardFreeBuffers();
        } catch (Exception unavailable) { Log.w("Xdesx","window buffer trim",unavailable); }
    }

    private void send(ImageReader src,HardwareBuffer buffer) throws Exception {
        if (stream==null) {
            try { System.loadLibrary("xdesx_android_frame"); }
            catch (UnsatisfiedLinkError e) { throw new IOException("missing AHardwareBuffer sender",e); }
            stream=server.xdesxSocket(key);
            write(-1,1);
            Looper.myLooper().getQueue().addOnFileDescriptorEventListener(stream.getFileDescriptor(),
                MessageQueue.OnFileDescriptorEventListener.EVENT_INPUT,this::ack);
        }
        long id=bufferId(buffer);
        boolean known=src==streamReader && id!=0 && imported.contains(id);
        if (!known && (src!=streamReader || id==0 || imported.size()>=8)) {
            write(3,0,0,0,0); // the client keeps at most 8
            imported.clear();
            streamReader=src;
        }
        write(known?1:2,buffer.getWidth(),buffer.getHeight(),(int)(id>>>32),(int)id);
        latestImport=id;
        if (known) return;
        if (sendBuffer(buffer,stream.getFd())!=0) throw new IOException("AHardwareBuffer not sent");
        imported.add(id);
    }

    private int ack(FileDescriptor fd,int events) {
        if (stopped) return 0;
        try {
            if ((events & MessageQueue.OnFileDescriptorEventListener.EVENT_ERROR)!=0 || Os.read(fd,ackByte,0,1)!=1)
                throw new EOFException("X client closed the frame stream");
        } catch (Exception e) {
            if (!stopped) { Log.e("Xdesx","frame ack "+component,e); stop(); }
            return 0;
        }
        if (shown==null) {
            stage("first-x-ack");
            Log.i("Xdesx","first X frame acknowledged on display "+display);
        }
        if (shown!=null) shown.close();
        if (shownReader!=streamReader && retired.remove(shownReader)) closeReader(shownReader);
        shownReader=streamReader;
        shown=sent;
        shownMatches=sentMatches;
        sent=null;
        if (trimAfterAck!=null) {
            MemoryPressure.Tier pending=trimAfterAck;
            trimAfterAck=null;
            trimOnFrames(pending);
        }
        ImageReader current=reader;
        if (current!=null) frame(current);
        return MessageQueue.OnFileDescriptorEventListener.EVENT_INPUT;
    }

    // No new virtual display frame is guaranteed after losing a live layer.
    // Transfer the last released image back to the existing X stream once.
    private boolean replay(ImageReader src,Image image) {
        if (stopped || src!=reader || sent!=null || hiddenImage!=null)
            return false;
        if (refreshPaused || minimized || nativeFullscreen || returning) {
            hiddenImage=image;
            hiddenReader=src;
            hiddenReplay=true;
            return true;
        }
        try (HardwareBuffer buffer=image.getHardwareBuffer()) {
            send(src,buffer);
            sentMatches=true;
            sent=image;
            direct.sentToProxy(true);
            stage("proxy-resumed");
            return true;
        } catch (Exception e) {
            Log.w("Xdesx","Could not restore proxy image",e);
            return false;
        }
    }

    private boolean holdForReturn() {
        return direct!=null && (nativeFullscreen || minimized || returning);
    }

    private boolean firstFrameSent;
    private int sentFrames;
    private long countedSince;
    // Older ImageReader implementations acquire the image synchronously.
    private static boolean readyForRead(Image image) throws java.io.IOException {
        if (Build.VERSION.SDK_INT < 33) return true;
        try (SyncFence fence=image.getFence()) {
            return !fence.isValid() || fence.await(Duration.ofSeconds(1));
        }
    }

    private void frame(ImageReader src) {
        frame(src,false);
    }
    private void frame(ImageReader src,boolean timedOut) {
        if (stopped || src!=reader || sent!=null) return; // the ack calls this again
        try {
            Image latest=src.acquireLatestImage();
            // The empty virtual display can post a buffer before create returns.
            if (latest!=null && display<0) { latest.close(); return; }
            // Keep the newest window-sized frame even if the producer goes
            // quiet before restore. The fullscreen virtual display can still
            // post buffers at the external screen size during the move.
            if (latest!=null && holdForReturn() &&
                    (latest.getWidth()!=src.getWidth() || latest.getHeight()!=src.getHeight())) {
                latest.close();
                latest=null;
            }
            boolean replaced=latest!=null && hiddenImage!=null && hiddenReader==src;
            if (hiddenImage!=null && (latest!=null || hiddenReader!=src)) {
                hiddenImage.close();
                hiddenImage=null;
                hiddenReader=null;
                hiddenReplay=false;
            }
            if (latest!=null) {
                hiddenImage=latest;
                hiddenReader=src;
            }
            if (hiddenImage==null || refreshPaused || holdForReturn()) return;
            if (direct!=null && !hiddenReplay && !timedOut && shownReader==src && shownMatches &&
                    direct.defer(src,replaced)) return;
            Image image=hiddenImage;
            boolean replayed=hiddenReplay;
            hiddenImage=null;
            hiddenReader=null;
            hiddenReplay=false;
            try {
                if (direct==null && (nativeFullscreen || minimized)) { image.close(); return; }
                try (HardwareBuffer buffer=image.getHardwareBuffer()) {
                    boolean matches=buffer.getWidth()==src.getWidth() && buffer.getHeight()==src.getHeight();
                    if (traceStart!=0 && !matches && ++staleSizes<=3) stage("stale-size");
                    if (traceStart!=0 && !firstSizedImage && matches) {
                        firstSizedImage=true;
                        stage("first-sized-image");
                    }
                    boolean ready=readyForRead(image);
                    // A fence from a retired reader must not close a replacement
                    // window or repaint the proxy after a fullscreen switch.
                    if (stopped || src!=reader) { image.close(); return; }
                    if (nativeFullscreen || minimized || returning || (direct!=null && refreshPaused)) {
                        if (direct!=null && matches && ready) {
                            hiddenImage=image;
                            hiddenReader=src;
                            hiddenReplay=replayed;
                        } else image.close();
                        return;
                    }
                    if (!ready) { image.close(); stop(); return; }
                    if (direct!=null) {
                        // Each reader starts with a real X frame to seed the
                        // resize background and guarantee a working fallback.
                        if (!replayed && matches && shownReader==src && shownMatches &&
                                direct.submit(display,proxyCookie,src,image,buffer)) return;
                    }
                    send(src,buffer);
                    if (direct!=null) direct.sentToProxy(replayed);
                    if (replayed) stage("proxy-resumed");
                    if (!firstFrameSent) stage("first-x-send");
                    sentMatches=matches;
                    sent=image; // closed after the next frame's ack
                    sentFrames++;
                    long now=android.os.SystemClock.uptimeMillis();
                    if (countedSince==0) countedSince=now;
                    else if (now-countedSince>=5000) {
                        Log.i("Xdesx","window "+component+": "+sentFrames+" frames to X in "+(now-countedSince)+" ms");
                        sentFrames=0; countedSince=now;
                    }
                    if (!firstFrameSent) { firstFrameSent=true; Log.i("Xdesx","imported "+component+" "+buffer.getWidth()+"x"+buffer.getHeight()); }
                }
            } catch (Exception e) {
                if (sent!=image) image.close();
                throw e;
            }
        } catch(Exception e) {
            if (!stopped && src==reader) {
                Log.e("Xdesx","frame "+component,e);
                stop();
            }
        }
    }
}
