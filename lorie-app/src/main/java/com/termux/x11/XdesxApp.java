package com.termux.x11;

import android.app.Activity;
import android.app.Application;
import android.content.Context;
import android.content.res.Configuration;
import android.content.res.Resources;
import android.os.Bundle;
import java.util.Locale;
import java.util.WeakHashMap;

/** Apply desktop language inside our process. A framework locale relaunch tears down the X session. */
public final class XdesxApp extends LorieApp implements Application.ActivityLifecycleCallbacks, MainActivity.DesktopTouch {
    @Override public boolean directTouch(LorieView view,android.view.MotionEvent event) {
        return desktopController!=null && desktopController.wiredTouch(view,event);
    }
    @Override public void cancelTouch(LorieView view) {
        if (desktopController!=null) desktopController.cancelWiredTouch(view);
    }

    private final WeakHashMap<Activity,Boolean> screens=new WeakHashMap<>();
    private final MemoryPressure memory = new MemoryPressure();

    @Override public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        trimDesktop(MemoryPressure.trim(level, visibleDesktop != null || carSurface != null), level);
    }

    @Override public void onLowMemory() {
        super.onLowMemory();
        trimDesktop(MemoryPressure.Tier.ALL_FREE, -1);
    }

    // Android 14+ can omit running-low callbacks. Sample once after a launch has allocated its
    // working set. There is no observer, timer or system call on the frame and idle paths.
    void windowOpened() {
        if (!memory.afterLaunch(android.os.SystemClock.uptimeMillis())) return;
        new android.os.Handler(getMainLooper()).postDelayed(() -> {
            if (desktopController == null) return;
            android.app.ActivityManager.MemoryInfo info = new android.app.ActivityManager.MemoryInfo();
            try {
                getSystemService(android.app.ActivityManager.class).getMemoryInfo(info);
            } catch (RuntimeException unavailable) { return; }
            trimDesktop(MemoryPressure.sample(info.lowMemory, info.availMem, info.threshold), 0);
        }, 2000);
    }

    private void trimDesktop(MemoryPressure.Tier tier, int level) {
        if (desktopController == null || !memory.accept(tier, android.os.SystemClock.uptimeMillis())) return;
        int scheduled = desktopController.trimWindows(tier);
        // The panel already watches xd/run. Dropping cache references preserves visible GTK images.
        java.io.File signal = new java.io.File(getFilesDir(), "xd/run/trim-icons");
        boolean sent = false;
        try {
            if (signal.getParentFile().isDirectory())
                sent = signal.createNewFile() || signal.setLastModified(System.currentTimeMillis());
        } catch (java.io.IOException | SecurityException ignored) {}
        android.util.Log.i("Xdesx", "memory trim level=" + level + " tier=" + tier +
                " panelSignal=" + sent + " readersScheduled=" + scheduled);
    }

    @Override protected boolean showX11ControlsNotification() { return false; }

    @Override public void onCreate() {
        super.onCreate();
        refreshLanguage();
        Style.applyAppearance(this, Style.usesDark(this, getSharedPreferences("xdesx-panel", MODE_PRIVATE).getInt("appearance", 0)));
        registerActivityLifecycleCallbacks(this);
        // desktopVisible() reads the desktop window's display: follow a move as a start would be followed
        MainActivity.displayMoved = () -> {
            syncEditorHost();
            if (desktopChanged != null) desktopChanged.run();
        };
        // The X output's name is the kind of display the desktop is on (LorieView.outputName) and the server publishes
        // it for the desktop's checks: only the app can tell a monitor from the phone's own screen
        LorieView.realDisplay = TargetDisplay::isReal;
        LorieView.phoneDesktopRender = () -> desktopController == null ? 0 : desktopController.phoneDesktopRender();
        getSystemService(android.hardware.display.DisplayManager.class).registerDisplayListener(outputConnections, null);
        // The shell's hooks (install/start/status/kill-x over adb): guarded by a permission only shell and system hold,
        // so they exist in release builds too — the acceptance scripts in linux/check have no other way in
        BuiltinLinux.registerDebug(this);
        // An install that was cut off continues here, from the byte it reached (BuiltinLinux.resumeInstall)
        BuiltinLinux.get(this).resumeInstall();
        // The child-process limit is re-applied here rather than frozen device-wide (Background.ensureExemptions):
        // a reboot or a remote config can take it back, and this costs one settings read when it is still in place
        new Thread(() -> Background.ensureExemptions(this), "xdesx-exemptions").start();
    }
    private void localize(Context screen) {
        int choice=getSharedPreferences("xdesx-panel",MODE_PRIVATE).getInt("language",0);
        // Preserve the user's fallback languages in system mode. A single locale loses the
        // second preferred language when the first one isn't among our three translations.
        android.os.LocaleList locales = Resources.getSystem().getConfiguration().getLocales();
        if (choice >= 1 && choice <= 3) {
            locales = new android.os.LocaleList(choice == 1 ? Locale.ENGLISH :
                    choice == 2 ? Locale.SIMPLIFIED_CHINESE : Locale.TRADITIONAL_CHINESE);
        } else if (android.os.Build.VERSION.SDK_INT >= 33) {
            android.app.LocaleManager manager = screen.getSystemService(android.app.LocaleManager.class);
            if (manager != null) {
                android.os.LocaleList appLocales = manager.getApplicationLocales();
                if (!appLocales.isEmpty()) locales = appLocales;
            }
        }
        Resources res=screen.getResources();
        Configuration config=new Configuration(res.getConfiguration());
        if(locales.equals(config.getLocales()))return;
        config.setLocales(locales);
        res.updateConfiguration(config,res.getDisplayMetrics());
    }
    private IInjector clipboardInjector;

    /** The phone's copies reach Ubuntu and every Mac through the injector's watch, also while an Android window inside
     * the desktop has the focus and xdesx itself cannot read the clipboard. */
    synchronized void clipboardInjector(IInjector injector) {
        clipboardInjector = injector;
        syncLoginKeyboard();
        if (injector == null) return;
        try {
            injector.watchClipboard(true);
            ShareHub hub = ShareHub.peek();
            if (hub != null) hub.phone(injector.clipboardText());
        } catch (android.os.RemoteException | RuntimeException e) { android.util.Log.w("XDesX","Clipboard listener unavailable",e); }
    }

    // Display ids identify a connection. Keep denials across controller recreation, and
    // forget them on unplug even if no activity is listening at the time. Ending the desktop
    // forgets them too: this process outlives it, and opening xdesx again is a new attempt.
    final java.util.Set<Integer> deniedDesktopOutputs = new java.util.HashSet<>();
    // Connections whose refusal the user has already been told about: a retry that fails again stays quiet
    final java.util.Set<Integer> toldDesktopOutputs = new java.util.HashSet<>();
    void forgetDeniedOutputs() {
        deniedDesktopOutputs.clear();
        toldDesktopOutputs.clear();
    }
    private final android.util.SparseLongArray outputRetried = new android.util.SparseLongArray();
    private final android.hardware.display.DisplayManager.DisplayListener outputConnections =
            new android.hardware.display.DisplayManager.DisplayListener() {
        public void onDisplayAdded(int id) {}
        // A refusing display can change state without an unplug (the user switches it from mirror to extend):
        // forget the refusal and let the controller try again, at most every 5 s per display.
        public void onDisplayChanged(int id) {
            long now = android.os.SystemClock.uptimeMillis();
            if (!deniedDesktopOutputs.contains(id) || now - outputRetried.get(id, -10000) < 5000) return;
            outputRetried.put(id, now);
            deniedDesktopOutputs.remove(id);
            if (desktopController != null) desktopController.retryOutput();
        }
        public void onDisplayRemoved(int id) {
            deniedDesktopOutputs.remove(id);
            toldDesktopOutputs.remove(id);
            outputRetried.delete(id);
        }
    };

    XdesxActivity desktopController;
    private XdesxCarActivity carOwner;
    PhoneDesktopViewport carViewport() { return carOwner==null ? null : carOwner.viewport; }
    android.view.Surface carSurface;
    int carWidth, carHeight;

    void carOutput(XdesxCarActivity owner, android.view.Surface surface, int width, int height) {
        if (surface == null && owner != carOwner) return;
        carOwner = surface == null ? null : owner;
        carSurface = surface;
        carWidth = width;
        carHeight = height;
        if (desktopController != null) desktopController.updateCarSurface();
    }

    int activeDesktopDisplay = android.view.Display.INVALID_DISPLAY;
    int phoneDesktopId = android.view.Display.INVALID_DISPLAY;
    public com.termux.x11.mac.Passthrough.Provider directMac(int display, boolean desktop, boolean hevc) {
        if (display < 0 || display != WirelessDisplay.displayId()) return null;
        if (desktop && (desktopController == null || !desktopController.directMacFullscreen(display))) return null;
        WirelessDisplay output = WirelessDisplay.get(this);
        if (!output.canForward(hevc)) return null;
        return new com.termux.x11.mac.Passthrough.Provider() {
            @Override public boolean accepts(int w, int h) { return output.fitsMacPicture(w, h); }
            @Override public com.termux.x11.mac.Passthrough open(int target, Runnable ask) {
                return output.openNativeMac(target, hevc, ask);
            }
        };
    }

    public int desktopScale(){
        XdesxActivity controller = desktopController;
        if (controller != null && activeDesktopDisplay >= 0) return controller.uiScale(); // the current screen's
        android.view.Display hdmi=TargetDisplay.real(getSystemService(android.hardware.display.DisplayManager.class));
        return hdmi==null?100:getSharedPreferences("xdesx-panel",MODE_PRIVATE).getInt(ScreenProfiles.wiredKey(hdmi)+"/scale",XdesxPanelState.DEFAULT_SCALE);
    }
    /** The current desktop screen's render %: a Mac on it, in an X window or fullscreen, is HiDPI only at 100
     *  (ScreenShareSizing.window). */
    /** Physical screen pixels for a Mac picture w×h on displayId: fullscreen it is the screen's own; in an X window
     *  its pixels are X pixels, which the render % makes fewer than the screen shows (ScreenShareSizing.window). */
    public int[] macScreenPixels(int displayId,int w,int h){
        XdesxActivity controller = desktopController;
        if (controller == null || activeDesktopDisplay < 0 || !controller.xWindowDisplay(displayId)) return new int[]{w,h};
        int render = Math.max(25, controller.uiRender());
        return new int[]{Math.round(w * 100f / render), Math.round(h * 100f / render)};
    }
    /** The X desktop's UI size as a factor (1 at 100%) when displayId shows an X window, else 0. */
    float xWindowScale(int displayId){
        XdesxActivity controller = desktopController;
        if (controller == null || activeDesktopDisplay < 0 || !controller.xWindowDisplay(displayId)) return 0f;
        return controller.uiScale() / 100f;
    }
    /** Mac cursor points use X pixels inside a window and output pixels after moving to fullscreen. */
    public float desktopCursorScale(int displayId) {
        float window = xWindowScale(displayId);
        return window > 0 ? window : desktopScale() / (float) Math.max(25, desktopRender());
    }
    public int desktopRender(){
        XdesxActivity controller = desktopController;
        return controller != null && activeDesktopDisplay >= 0 ? controller.uiRender() : 100;
    }
    void refreshLanguage() {
        localize(this);
        for(Activity screen:screens.keySet())localize(screen);
    }
    @Override public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        refreshLanguage();
        Style.applyAppearance(this, Style.usesDark(this, getSharedPreferences("xdesx-panel", MODE_PRIVATE).getInt("appearance", 0)));
    }
    @Override public void onActivityPreCreated(Activity screen,Bundle state) {
        screens.put(screen,true);
        localize(screen);
    }
    @Override public void onActivityDestroyed(Activity screen){screens.remove(screen);}
    @Override public void onActivityCreated(Activity screen,Bundle state){}
    private Activity visibleDesktop, unfocusableHost;
    private int editorHostDisplay=-1;
    private final android.os.Handler main=new android.os.Handler(android.os.Looper.getMainLooper());
    private final Runnable refreshEditorHost=this::syncEditorHost;

    void editorHostDisplay(int display) {
        editorHostDisplay=display;
        syncEditorHost();
    }

    void syncEditorHost() {
        if (android.os.Looper.myLooper()!=android.os.Looper.getMainLooper()) {
            main.post(refreshEditorHost);
            return;
        }
        XdesxWindow active=XdesxWindow.focused();
        // A mouse down on a focusable HDMI Activity raises X before it forwards the event.
        // Chrome dismisses the active menu on that blur. Leave X touchable and give its
        // keyboard focus back as soon as the Android client stops owning the editor.
        Activity target=editorHostDisplay>0 && desktopVisible(editorHostDisplay) && active!=null && active.ownsAndroidEditor()
                ? visibleDesktop : null;
        if (unfocusableHost==target) return;
        int flag=android.view.WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE;
        if (unfocusableHost!=null) {
            if (!unfocusableHost.isDestroyed()) unfocusableHost.getWindow().clearFlags(flag);
            unfocusableHost=null;
        }
        if (target!=null && (target.getWindow().getAttributes().flags & flag)==0) {
            target.getWindow().addFlags(flag);
            unfocusableHost=target;
        }
    }
    private final java.util.Set<Activity> externalLogins=new java.util.HashSet<>();
    private void syncLoginKeyboard() {
        if (clipboardInjector==null) return;
        boolean phoneLogin=false;
        for (Activity login:externalLogins) {
            if (login.getDisplay()!=null && login.getDisplay().getDisplayId()==android.view.Display.DEFAULT_DISPLAY) {
                phoneLogin=true;
                break;
            }
        }
        try { clipboardInjector.phoneLoginKeyboard(phoneLogin); }
        catch (android.os.RemoteException e) { android.util.Log.w("XDesX","login keyboard route",e); }
    }
    private Runnable desktopChanged;
    void observeDesktop(Runnable listener) {desktopChanged=listener;}
    boolean desktopVisible(int display) {
        return externalLogins.isEmpty() && visibleDesktop!=null && visibleDesktop.getDisplay()!=null &&
            visibleDesktop.getDisplay().getDisplayId()==display;
    }
    @Override public void onActivityStarted(Activity screen){
        if(screen instanceof com.termux.x11.screenshare.ScreenShareLoginActivity &&
                screen.getIntent().hasExtra(com.termux.x11.screenshare.ScreenShareLoginActivity.EXTRA_DISPLAY)) {
            externalLogins.add(screen);
            syncEditorHost();
            if(desktopChanged!=null)desktopChanged.run();
            syncLoginKeyboard();
        }
        showDesktop(screen);
    }
    // After an update Android restores the viewer's task by itself, without our extra. The intent that has it comes
    // after the start, and between it and the next stop only a resume follows.
    @Override public void onActivityResumed(Activity screen){showDesktop(screen);}
    private void showDesktop(Activity screen){
        if(visibleDesktop==screen || !(screen instanceof MainActivity) || !screen.getIntent().getBooleanExtra("xdesx_quiet",false))return;
        visibleDesktop=screen;
        syncEditorHost();
        if(desktopChanged!=null)desktopChanged.run();
    }
    @Override public void onActivityPaused(Activity screen){}
    @Override public void onActivityStopped(Activity screen){
        if(externalLogins.remove(screen)){
            syncLoginKeyboard();
            syncEditorHost();
            if(desktopChanged!=null)desktopChanged.run();
        }
        if(visibleDesktop==screen){
            visibleDesktop=null;
            syncEditorHost();
            if(desktopChanged!=null)desktopChanged.run();
        }
    }
    @Override public void onActivitySaveInstanceState(Activity screen,Bundle state){}
}
