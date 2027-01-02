package com.termux.x11;

import android.content.pm.ActivityInfo;
import android.app.Activity;
import android.app.ActivityOptions;
import android.content.*;
import android.content.pm.ResolveInfo;
import android.hardware.display.DisplayManager;
import android.hardware.input.InputManager;
import android.os.*;
import android.util.Base64;
import android.util.Log;
import android.view.*;
import android.widget.Toast;
import io.github.n2ray.xdesx.input.Caps;
import io.github.n2ray.xdesx.input.GestureOutput;
import io.github.n2ray.xdesx.input.Input;
import io.github.n2ray.xdesx.input.PadActions;
import io.github.n2ray.xdesx.input.Tuning;
import com.termux.x11.screenshare.ScreenShareActivity;
import java.io.*;
import java.util.*;
import org.json.JSONArray;

/** Minimal phone controller for the native Termux energy experiment. */
public final class XdesxActivity extends DesktopBackActivity implements DisplayManager.DisplayListener, InputManager.InputDeviceListener {
    private final WindowInputState.PhoneTargets phoneTargets=new WindowInputState.PhoneTargets();
    private final DesktopInput input = new DesktopInput();
    private final class WindowCycle {
        private boolean held;
        private int steps;

        void step(int direction) {
            if (!held) { input.key(56,true); held=true; }
            if (direction<0) input.key(42,true);
            input.tapKey(15);
            if (direction<0) input.key(42,false);
            steps+=direction;
        }

        void finish(boolean cancel) {
            if (!held) return;
            if (cancel || steps==0) input.tapKey(1);
            input.key(56,false);
            held=false;
            steps=0;
        }

        /** The list up for a moment and let go again: a look at every window without stepping (four fingers up). */
        void show() {
            step(1);
            settingsHandler.removeCallbacks(cycleLetGo);
            settingsHandler.postDelayed(cycleLetGo,CYCLE_SHOW_MS);
        }
    }
    private final WindowCycle viewportCycle=new WindowCycle(), padCycle=new WindowCycle();
    /** How long the window list stays up for a peek (four fingers up) before it lets go. */
    private static final long CYCLE_SHOW_MS=1500;

    // --- One input pipeline (INPUT.md §9): every device of the phone reaches the content through the Router, which
    // keeps what each of them holds, lets go of exactly that when the input leaves (§2 cancel), and turns semantic
    // actions into keys for a whole desktop (Alt+Tab held, Ctrl+Alt+D) or asks this shell for the rest. What the shell
    // does with those is PadActions (input-core), where a test holds every action against SHORTCUTS.md §5.
    private final Router router = new Router(new Router.Host() {
        @Override public InputSink current() { return content; }
        @Override public void hostAction(InputSink target,int action,int arg) { shellAction(action,arg); }
        @Override public void caretMayMove() { if (mouse!=null) mouse.bridge().forgetSoon(); }
    });
    /** The phone's touchpad and its key row, one device each, so cancel lets go of each surface on its own. */
    private final Router.Device padIn=router.device(Router.PHONE_PAD), keysIn=router.device(Router.PHONE_KEYS);

    /**
     * The content under the phone's pointer as the Router's target. Each call does exactly what the shell did per
     * event before; the Router only adds what a press holds and what cancel lets go of.
     */
    private final InputSink content=new InputSink() {
        @Override public Caps caps() {
            XdesxWindow w=phoneInputTarget();
            return w==null ? Caps.X11_DESKTOP : !w.androidEditor() ? Caps.MAC_WINDOW : Caps.ANDROID_APP;
        }
        @Override public void move(int dx,int dy) { movePointer(dx,dy); }
        @Override public void moveToFraction(float x,float y) { browserPointer(x,y); }
        @Override public void touches(int action,int[] ids,float[] x,float[] y) { browserTouches(action,ids,x,y); }
        @Override public void touchMode(boolean tablet) {
            if (webTouch.onPicture()!=tablet && remoteAppTouch) cancelRemoteTouch();
            webTouch.onPicture(tablet);
        }
        @Override public void warpTo(float x,float y) { input.warpTo(x,y); }
        @Override public boolean pointerPlace(float[] out) { return input.pointerPlace(out); }
        @Override public void pointerGone() { input.pointerGone(); }
        @Override public void button(int button,boolean down) {
            if (down) input.restoreFingerCursor();
            if (!gestureInput(2,button,down?1:0)) input.button(button,down);
        }
        @Override public void click(int button) { button(button,true); button(button,false); }
        @Override public void scroll(int dy,int dx) { scrollFine(dy,dx,Input.WHEEL); }
        @Override public boolean scrollFine(float dy,float dx,int phase) {
            return padInput(3,dx,dy) || input.scrollFine(dy,dx,phase);
        }
        @Override public void key(int scan,boolean down) { phoneKey(scan,down); }
        @Override public boolean takesRepeats() { return false; } // X repeats a held key by itself (INPUT.md §5.4)
        @Override public void tapKey(int scan) { phoneTapKey(scan); }
        @Override public void text(String s) { phoneText(s); }
    };

    private XdesxRuntime runtime;
    private XdesxCast cast;
    private int castDisplay=Display.INVALID_DISPLAY;
    private volatile CastCursor castCursor;
    private android.graphics.Bitmap castArrow;
    private int castHotspot, castWidth, castHeight;
    private final Runnable followCastCursor = new Runnable() {
        public void run() {
            if (castCursor == null) return;
            boolean desktop = casting() && !switching && fullWindow == null && !linuxGameCapture;
            boolean androidApp = casting() && !switching && fullWindow != null && !fullWindow.mac()
                    && !gamePassthrough && castArrow != null && desktopNative;
            if (androidApp) castCursor.followApp(injector, fullWindow.displayId(), castDisplay,
                    castArrow, castHotspot, castWidth, castHeight);
            else castCursor.follow(castDisplay, desktop ? DesktopInput.view() : null);
            input.keepCursorHidden();
            if (castDisplay > 0) settingsHandler.postDelayed(this, androidApp ? 8 : desktop ? 10 : 100);
        }
    };
    /** A cable comes first: plugging one in takes the desktop from a wireless display (place ends that one then). */
    private Display output(){
        XdesxApp app=(XdesxApp)getApplication();
        for (Display d:displays.getDisplays())
            if (TargetDisplay.isWired(d) && !app.deniedDesktopOutputs.contains(d.getDisplayId())) return d;
        int id=WirelessDisplay.displayId();
        Display wireless=id>0?displays.getDisplay(id):null;
        if (wireless!=null) return wireless;
        for (Display d:displays.getDisplays())
            if (TargetDisplay.isReal(d) && !app.deniedDesktopOutputs.contains(d.getDisplayId())) return d;
        return null;
    }
    private boolean casting(){return castDisplay>0 && external==castDisplay;}
    private XdesxLinux linux;
    private XdesxMacProfiles macProfiles;
    private XdesxNotifications notifications;
    private XdesxPanelState panel;
    private DesktopWidgets widgets;
    private final Handler settingsHandler=new Handler(Looper.getMainLooper());
    private HdmiRotation hdmiRotation;
    private final Runnable revertRotation = () -> {
        hdmiRotation.rollback();
        panel.rotation=hdmiRotation.angle();
        panel.publish();
    };
    private void attachRotation() {
        if (external<=0 || panel==null) return;
        panel.rotation=hdmiRotation.attach(displays.getDisplay(external),injector);
        panel.publish();
    }
    private int savedRender;
    private final Runnable revertRender=() -> {
        if (savedRender==0) return;
        panel.render=savedRender;
        savedRender=0;
        applyDisplay();
        panel.publish();
    };
    private KeyInputView mouse;
    private float restX,restY;
    private XdesxWindow fullWindow;
    private GameControls games;
    private DesktopCapture recorder;
    private int recordableWindow = -1;
    private String linuxApp = "x-active-changed";
    private boolean switching, gamePassthrough, leavingGameTouch, hideImeOnReturn, phoneImeVisible;
    private void setGame(boolean on) {
        if (on && phoneMode && !hasExternalInput()) return;
        if (injector != null) try { injector.setGameMode(on); }
        catch (RemoteException e) { error(e.toString()); }
    }
    private final IInjectorListener fullscreenEvents = new IInjectorListener.Stub() {
        public void onForwarding(boolean on,int count) {}
        public void onMessage(String message) {
            if (ShellText.code(ShellText.INJECT_REFUSED).equals(message))
                runOnUiThread(() -> {
                    castArrow = null;
                    if (castCursor != null && fullWindow != null && !fullWindow.mac())
                        castCursor.follow(-1, null);
                });
            if (ShellText.code(ShellText.TEXT_NOT_SENT).equals(message))
                error(ShellText.localize(XdesxActivity.this,message));
        }
        public void onAppInSession(boolean inSession) {}
        public void onButtonUp() {}
        public void onTopApp(String pkg) {}
        public void onFingers(float[] x,float[] y) {}
        public void onEdgePush(int edge,int dx,int dy,boolean held,int x,int y,boolean left) {}
        public void onClipboard(String text) {
            ShareHub hub = ShareHub.peek();
            if (hub != null) hub.phone(text);
        }
        @Override public void onFullscreenSecure(int window, boolean secure) {
            runOnUiThread(() -> {
                if (isDestroyed()) return;
                recordableWindow = secure ? -1 : window;
                updateCaptureSource();
            });
        }
        @Override public void onReturnToWindow(int window) {
            runOnUiThread(() -> {
                if (fullWindow != null && fullWindow.displayId() == window) returnToWindow();
            });
        }
        @Override public void onGameMode(boolean on) {
            runOnUiThread(() -> {
                if (on) {if(functionKeys!=null)functionKeys.release();releasePhoneKeys(-1);}
                gamePassthrough = on && fullWindow != null;
                refreshPhoneControls();
                if (gamePassthrough) Toast.makeText(XdesxActivity.this,
                    getString(com.termux.x11.app.R.string.xu_game_input_hint), Toast.LENGTH_SHORT).show();
            });
        }
        @Override public void onCursor(int x, int y) {
            CastCursor cursor = castCursor;
            if (cursor != null) cursor.position(x, y);
        }
    };

    private void returnToWindow() {
        if (switching || isFinishing() || isDestroyed()) return;
        if (fullWindow != null) toggleWindow(fullWindow);
        else if (xFullscreen) {
            panel.returnSequence++;
            panel.publish();
        }
    }

    private void toggleWindow(XdesxWindow w) {
        padCycle.finish(true);
        if (pad!=null) pad.cancel();
        Display d=displays.getDisplay(external);
        if (w==null) return;
        if (d==null || switching || (fullWindow!=null && fullWindow!=w)) {
            w.cancelInitialFullscreen();
            return;
        }
        IInjector service = injector;
        if (service == null) { w.cancelInitialFullscreen(); return; }
        games.exit();
        recordableWindow = -1;
        recorder.source(-1,null);
        if(functionKeys!=null)functionKeys.release();
        releasePhoneKeys(-1);
        mouse.releaseMouse();
        cancelDesktopGestures();
        if (w.mac()) ScreenShareActivity.releaseInput(w.fullscreen()?external:w.displayId());
        switching=true;
        stopWindowCapture();
        syncDesktopKeys();
        android.graphics.Point size=outputSize(d);
        int enteringRotation=d.getRotation();
        View arrow=CursorOverlay.arrow(this,panel.scale/(float)Math.max(25,panel.render)); // the app's dp: scale/render px
        int side=arrow.getLayoutParams().width;
        arrow.layout(0,0,side,side);
        android.graphics.Bitmap cursor=android.graphics.Bitmap.createBitmap(side,side,android.graphics.Bitmap.Config.ARGB_8888);
        arrow.draw(new android.graphics.Canvas(cursor));
        final int target=external, hotspot=CursorOverlay.arrowTipX(arrow);
        // Like HdmiScale on HDMI: the app arrives at its density instead of being reconfigured (or relaunched) after.
        // Leaving, the phone desktop gets 160 back once the app is gone (below).
        if (fullWindow==null && !w.mac() && target==phoneDisplay) applyPhoneDensity(w.fullscreenDpi());
        new Thread(() -> {
            boolean ok=false;
            try { service.setMouseSpeed(panel.mouseSpeed / 100f); ok=w.toggle(target,cursor,hotspot,size.x,size.y); }
            catch(RemoteException e) { Log.w("Xdesx","toggle",e); }
            boolean moved=ok;
            runOnUiThread(() -> {
                if (isDestroyed()) return;
                switching=false;
                if (moved) {
                    fullWindow=w.fullscreen() && windows.containsValue(w)?w:null;
                    castArrow = fullWindow != null && !w.mac() && target == castDisplay ? cursor : null;
                    castHotspot = hotspot;
                    bindPhoneSurface(false); // the app is shown by its display, the desktop by the renderer
                } else {
                    w.cancelInitialFullscreen();
                    error(getString(com.termux.x11.app.R.string.xu_switch_task,w.label()));
                }
                applyPhoneDensity(phoneDensity()); // 160 again after leaving or a failed move
                if (displays.getDisplay(target)==null && external==target) {
                    onDisplayRemoved(target);
                    return;
                }
                if (moved) gamePassthrough = false;
                refreshPhoneControls();
                if (moved && fullWindow != null) {
                    Display current=displays.getDisplay(target);
                    if (current!=null) {
                        android.graphics.Point now=outputSize(current);
                        updateFullscreenGeometry(now, enteringRotation!=current.getRotation());
                    }
                }
                syncDesktopKeys();
                if (fullWindow == null) {
                    hideImeOnReturn = moved;
                    capture();
                }
                else if (mouse.hasPointerCapture()) mouse.releasePointerCapture();
                syncMacKeyboard();
                if (moved && fullWindow==null && (leavePhoneRequested || output()!=null)) place();
                if (!moved) leavePhoneRequested=false;
            });
        },"xdesx-fullscreen").start();
    }
    private IMacKeyboard desktopKeys;
    private KeyRoute keyRoute=KeyRoute.ANDROID;
    private KeyRoute wantedRoute() {
        return KeyRoute.of(injector!=null && !switching && !isFinishing() && !isDestroyed(),
                loginEditorFocused() || cast!=null && cast.typing() || controls!=null && controls.typing(),
                windowCapture!=null, fullWindow!=null, fullWindow!=null && fullWindow.mac(),
                ((XdesxApp)getApplication()).desktopVisible(external));
    }
    private final PhoneImeFocus phoneImeFocus=new PhoneImeFocus();
    private final KeyRoute.VisibleIme visibleIme=new KeyRoute.VisibleIme();
    private PhoneImeFocus.Manual manualIme;
    private XdesxWindow manualEditor;
    private int manualDisplay;

    private boolean sameManualEditor() {
        return phoneResumed && !switching && !gamePassthrough && injector!=null &&
                manualEditor==phoneInputTarget() && manualDisplay==phoneInputDisplay(manualEditor) &&
                (manualEditor==fullWindow || manualEditor.ownsAndroidEditor()) && windowCapture==null;
    }

    private void cancelManualIme() {
        if (manualIme==null) return;
        manualIme.cancel();
        manualIme=null;
        manualEditor=null;
    }

    private void transferManualIme(boolean toPhone) {
        if (manualIme==null) return;
        boolean current=sameManualEditor();
        if (current) {
            try {
                injector.xdesxManualImeFocus(manualEditor.displayId(),manualDisplay,getTaskId(),
                        toPhone,SystemClock.uptimeMillis());
            } catch (RemoteException e) { Log.w("Xdesx","manual keyboard focus",e); }
        }
        if (!toPhone || !current) {
            int display=manualDisplay;
            boolean requested=manualIme.requested();
            cancelManualIme();
            syncPhoneImeFocus(wantedRoute());
            if (current && phoneImeVisible && phoneImeFocus.lent()) {
                // An automatic show can finish before our posted request runs.
                if (requested) visibleIme.shownManually(display);
                else visibleIme.shown(display);
            }
            if (current && !phoneImeVisible) restorePhoneIme();
        }
    }

    private void syncPhoneImeFocus(KeyRoute route) {
        if (isDestroyed()) return;
        XdesxWindow active=XdesxWindow.focused();
        boolean appEditor=active!=null && !active.mac() && active.ownsAndroidEditor();
        if (manualIme!=null && !sameManualEditor()) cancelManualIme();
        boolean playing = phoneResumed && games!=null && games.nativePad();
        phoneImeFocus.sync(getWindow(),manualIme==null && (playing || route.yieldPhoneIme(phoneResumed,desktopNative,appEditor)));
        visibleIme.keepOwner(phoneImeFocus.lent() && active!=null ? active.displayId() : -1);
    }

    // Android consumes system shortcuts before Activity key dispatch. The existing external
    // keyboard reader sends physical scan codes straight to their owner (KeyRoute).
    private void syncDesktopKeys() {
        ((XdesxApp)getApplication()).editorHostDisplay(injector!=null && !switching && fullWindow==null &&
                !isFinishing() && !isDestroyed() ? external : -1);
        KeyRoute route=wantedRoute();
        syncPhoneImeFocus(route);
        if (!linuxGameAvailable()) setLinuxGameCapture(false);
        if(route==keyRoute) {
            // Leaving an Android window need not change the physical key route.
            if (keyboardEditorPending && route==KeyRoute.DESKTOP) bindPendingDesktopEditor(DesktopInput.view());
            return;
        }
        Log.i("Xdesx","keyboard goes to "+route+(phoneImeVisible?", phone keyboard up":""));
        keyRoute=route;
        input.resetCapturedKeys();
        if (route==KeyRoute.DESKTOP) scheduleKeyboardRefresh();
        desktopKeys=route!=KeyRoute.ANDROID?new IMacKeyboard.Stub(){
            // The reader is told to end only after another one, or none, took its place here: this one failed
            public void reset(){runOnUiThread(()->{
                if(desktopKeys!=this)return;
                input.resetCapturedKeys();
                desktopKeys=null;
                keyRoute=KeyRoute.ANDROID;
                settingsHandler.postDelayed(()->{if(!isDestroyed())syncDesktopKeys();},1000);
            });}
            public void key(String device,int scan,int value){
                // Check on arrival and again at delivery: focus may change while this is queued.
                XdesxWindow owner=XdesxWindow.focused();
                if (owner!=null && owner.loginEditor() && owner.ownsAndroidEditor()) return;
                runOnUiThread(()->{
                    if(desktopKeys!=this || loginEditorFocused())return;
                    if(route==KeyRoute.MAC){fullscreenMacKey(device,scan,value);return;}
                    if(DesktopInput.view()==null)return;
                    if (value==1 && keyboardEditorPending && watchedEditor!=DesktopInput.view())
                        refreshKeyboardLayouts.run();
                    XdesxWindow focused=XdesxWindow.focused();
                    if (focused!=null && focused.loginEditor() && focused.ownsAndroidEditor()) return;
                    if (linuxGameCapture && focused!=null) setLinuxGameCapture(false);
                    input.capturedKey(device,scan,value,!linuxGameCapture && (focused==null || !focused.androidEditor()),
                            !linuxGameCapture && focused==null);
                });
            }
        }:null;
        if(injector!=null)try {injector.macKeyboard(desktopKeys);}
        catch(RemoteException e){desktopKeys=null;keyRoute=KeyRoute.ANDROID;Log.w("Xdesx","desktop keyboard route",e);}
    }
    /** Handle the local fullscreen and passthrough shortcuts before forwarding keys to the Mac. */
    private void fullscreenMacKey(String device,int scan,int value) {
        if (value==1 && scan==87 && input.superHeld()) {
            input.resetCapturedKeys();
            returnToWindow();
        } else if (value==1 && (scan==34 || scan==50 && gamePassthrough) && input.ctrlAltHeld()) {
            input.resetCapturedKeys();
            setGame(!gamePassthrough);
        } else input.macKey(ScreenShareActivity.padTarget(external),device,scan,value);
    }
    private IWindowPassthrough windowCapture;
    private int windowCaptureDisplay=-1;
    private boolean hasExternalInput() { return !physicalPointers.isEmpty() || !keyboards.isEmpty(); }
    private XdesxWindow phonePassthroughTarget() {
        XdesxWindow w=XdesxWindow.focused();
        return phoneDesktopActive() && desktopNative && fullWindow==null && !carActive && !casting() &&
                !phoneImeVisible && !refreshPaused && hasExternalInput() && w!=null && !w.loginEditor() && w.ownsAndroidEditor() &&
                ((XdesxApp)getApplication()).desktopVisible(external) ? w:null;
    }

    private void stopWindowCapture() {
        if (windowCapture==null) return;
        int id=windowCaptureDisplay;
        windowCapture=null;
        windowCaptureDisplay=-1;
        if (injector!=null) try { injector.windowPassthrough(id,null); }
        catch(RemoteException e) { Log.w("Xdesx","release window passthrough",e); }
        syncDesktopKeys();
        refreshPhoneControls();
    }

    private void startWindowCapture(XdesxWindow w) {
        if (injector==null) return;
        if (functionKeys!=null) functionKeys.release();
        releasePhoneKeys(-1);
        mouse.releaseMouse();
        windowCaptureDisplay=w.displayId();
        windowCapture=new IWindowPassthrough.Stub() {
            public void ended() { runOnUiThread(()->{
                if (windowCapture!=this) return;
                windowCapture=null;
                windowCaptureDisplay=-1;
                syncDesktopKeys();
                refreshPhoneControls();
            }); }
        };
        syncDesktopKeys();
        try {
            if (windowCapture!=null && injector.windowPassthrough(windowCaptureDisplay,windowCapture)) {
                Toast.makeText(this,com.termux.x11.app.R.string.xu_game_input_hint,Toast.LENGTH_SHORT).show();
                return;
            }
        } catch(RemoteException e) { Log.w("Xdesx","start window passthrough",e); }
        stopWindowCapture();
        error(getString(com.termux.x11.app.R.string.xu_window_input_unavailable));
    }

    void windowFocusChanged() {
        syncDesktopKeys();
        if (loginEditorFocused()) {
            releasePhoneKeys(-1);
            if (functionKeys!=null) functionKeys.release();
            keysIn.cancel();
        }
        if (mouse!=null) mouse.bridge().targetChanged();
        syncMacKeyboard();
        XdesxWindow w=phonePassthroughTarget();
        if (windowCapture!=null && (w==null || w.displayId()!=windowCaptureDisplay)) stopWindowCapture();
        else refreshPhoneControls();
    }

    private boolean linuxGameCapture;
    // Passthrough sends the keys raw through the grab route: never on without it
    private boolean linuxGameAvailable() {
        return wantedRoute()==KeyRoute.DESKTOP && external>0 && desktopNative && (!phoneMode || hasExternalInput()) &&
                !casting() && !carActive && !switching &&
                !phoneImeVisible && fullWindow==null && XdesxWindow.focused()==null;
    }
    private void setLinuxGameCapture(boolean on) {
        if (on==linuxGameCapture) return;
        MainActivity host=MainActivity.getInstance("");
        if (on && (!linuxGameAvailable() || host==null || DesktopInput.view()==null)) return;
        input.resetCapturedKeys();
        linuxGameCapture=on;
        if (host!=null) host.setLinuxGameCapture(on);
        if (on && phoneMode && injector!=null) try { injector.focusDisplay(external); }
        catch (RemoteException e) { Log.w("Xdesx","focus phone desktop for input passthrough",e); }
        refreshPhoneControls();
    }
    private boolean desktopNative;
    private void routeDesktop() {
        if(injector==null || external<=0 || desktopNative) return;
        try {
            if (fullWindow==null && !switching) HdmiScale.restore(this,injector,external);
            desktopNative=casting() ? injector.routeXdesxReceiver(external) : injector.routeXdesxdesxtop(external);
            MainActivity.xdesxHardwareCursor(desktopNative && !phoneMode && !casting());
            if(desktopNative && mouse.hasPointerCapture()) mouse.releasePointerCapture();
            refreshPhoneControls();
        } catch(RemoteException e){error(e.toString());}
    }
    private XdesxWindow phoneInputTarget() {
        return fullWindow!=null ? fullWindow : XdesxWindow.focused();
    }
    private int phoneInputDisplay(XdesxWindow target) {
        return target==fullWindow ? external : target==null ? -1 : target.displayId();
    }
    private final Set<Integer> physicalPointers=new HashSet<>();
    private boolean linearFullscreenPad;
    private int linearDisplay=-1;
    private boolean linearRequest;
    private int padButtons;

    private void refreshPhysicalPointer(int id) {
        InputDevice d=InputDevice.getDevice(id);
        boolean real=d!=null && !d.isVirtual() && d.isExternal() && !DesktopMouse.ours(d) &&
                (d.supportsSource(InputDevice.SOURCE_MOUSE) || d.supportsSource(InputDevice.SOURCE_TOUCHPAD) ||
                 d.supportsSource(InputDevice.SOURCE_MOUSE_RELATIVE));
        if (real) physicalPointers.add(id); else physicalPointers.remove(id);
    }

    private boolean macStreamPad() {
        return fullWindow!=null && !fullWindow.androidEditor() &&
                com.termux.x11.screenshare.ScreenShareActivity.fullscreenPadReady(external);
    }

    private void updateFullscreenPad() {
        int target=injector!=null && !switching && !gamePassthrough && fullWindow!=null?external:-1;
        boolean wanted=target>=0 && !macStreamPad() && physicalPointers.isEmpty();
        if(target==linearDisplay && (wanted==linearRequest || padButtons!=0))return;
        linearDisplay=target;
        linearRequest=wanted;
        linearFullscreenPad=false;
        if(target>=0) {
            try {linearFullscreenPad=injector.xdesxLinearFullscreenPad(target,wanted);}
            catch(RemoteException e){Log.w("Xdesx","fullscreen phone pointer",e);}
        }
    }

    private boolean padUsesSystemCurve() {
        updateFullscreenPad();
        return fullWindow!=null && !macStreamPad() && desktopNative && !linearFullscreenPad;
    }

    /** Alt with the right button resizes a window (wm/README.md). A Mac keeps its Option with a scroll. */
    private boolean padRightDrag(int meta) {
        XdesxWindow w=phoneInputTarget();
        return fullWindow==null && (w==null || !w.mac()) &&
                (input.altHeld() || keysIn.holdsScan(56) || router.device(Router.REMOTE).holdsScan(56) || (meta & KeyEvent.META_ALT_LEFT_ON)!=0);
    }

    private float padScale(boolean inX) {
        float scale=panel.scale/100f;
        if (!inX) return scale;
        // X pixels per pixel of the picture: the render % (X may be rendered below the screen's resolution), or
        // more or less while a fullscreen X window keeps its size letterboxed on another screen.
        LorieView v=DesktopInput.view();
        int shown=v==null ? 0 : v.getInputViewport().width(), x=v==null ? 0 : v.screenSize().x;
        return scale*(shown>0 && x>0 ? (float)x/shown : panel.render/100f);
    }

    private void gestureMove(int x,int y) {
        if(panel==null || switching || gamePassthrough)return;
        float speed=panel.padSpeed/100f;
        float dx=x*speed,dy=y*speed;
        if(fullWindow==null) {
            if(!phoneMode && !casting()) MainActivity.xdesxPhonePointer();
            input.moveCalibrated(dx*padScale(true),dy*padScale(true));
            return;
        }
        if(!padUsesSystemCurve()){dx*=padScale(false);dy*=padScale(false);}
        gestureInput(1,dx,dy);
    }

    private boolean gestureInput(int op,float x,float y) {
        if(switching || gamePassthrough)return true;
        updateFullscreenPad();
        if(fullWindow==null) {
            if(!phoneMode && !casting()) MainActivity.xdesxPhonePointer();
            return false;
        }
        if(linearFullscreenPad) {
            try {if(injector!=null)injector.xdesxNativeInput(op,x,y);}
            catch(RemoteException e){Log.w("Xdesx","fullscreen pad input",e);}
            return true;
        }
        return padInput(op,x,y);
    }

    private boolean padInput(int op, float x, float y) {
        if (!switching && fullWindow != null && !fullWindow.androidEditor() &&
                com.termux.x11.screenshare.ScreenShareActivity.fullscreenPad(external,op,x,y,
                        null)) return true;
        return nativeInput(op,x,y);
    }

    private boolean nativeInput(int op,float x,float y) {
        if (switching || gamePassthrough) return true;
        // Both halves of the phone must operate the same X pointer. The HDMI mouse seat
        // owns its own absolute position and would jump on the first touchpad click.
        if ((phoneMode || casting()) && fullWindow==null && op>=1 && op<=3) return false;
        if(desktopNative && op>=1 && op<=3 && injector!=null) {
            try {injector.desktopMouse(op,x,y);} catch(RemoteException e){error(e.toString());}
            return true;
        }
        if (fullWindow==null) return false;
        try { if (injector!=null) injector.xdesxNativeInput(op,x,y); }
        catch(RemoteException e) { error(e.toString()); }
        return true;
    }
    private final Map<String,XdesxWindow> windows = new HashMap<>();
    int trimWindows(MemoryPressure.Tier tier) {
        int scheduled=0;
        for (XdesxWindow window : windows.values()) if (window.trimMemory(tier)) scheduled++;
        if (phoneSink!=null && tier==MemoryPressure.Tier.ALL_FREE) {
            try {
                phoneSink.discardFreeBuffers();
                scheduled++;
            } catch (RuntimeException unavailable) { Log.w("Xdesx","phone sink trim",unavailable); }
        }
        return scheduled;
    }
    private DisplayManager displays;
    private InputManager devices;
    private final Set<Integer> keyboards=new HashSet<>();
    private boolean externalKeyboard(int id) {
        InputDevice d=devices.getInputDevice(id);
        return d!=null && !UhidKeyboard.owned(d.getName()) && !d.isVirtual() && d.isExternal() &&
                d.getKeyboardType()==InputDevice.KEYBOARD_TYPE_ALPHABETIC;
    }
    private boolean keyboardEditorPending;
    private LorieView watchedEditor;
    private final ViewTreeObserver.OnWindowFocusChangeListener editorFocus = focused -> {
        if (focused && keyboardEditorPending) scheduleKeyboardRefresh();
    };
    private void watchKeyboardEditor(LorieView view) {
        if (watchedEditor==view) return;
        if (watchedEditor!=null && watchedEditor.getViewTreeObserver().isAlive())
            watchedEditor.getViewTreeObserver().removeOnWindowFocusChangeListener(editorFocus);
        watchedEditor=view;
        if (view!=null) view.getViewTreeObserver().addOnWindowFocusChangeListener(editorFocus);
    }
    private void scheduleKeyboardRefresh() {
        settingsHandler.removeCallbacks(refreshKeyboardLayouts);
        settingsHandler.post(refreshKeyboardLayouts);
    }
    private final Runnable refreshKeyboardLayouts = this::refreshPhysicalLayouts;
    private void refreshPhysicalLayouts() {
        if (devices==null || isDestroyed() || isFinishing()) return;
        LorieView view=DesktopInput.view();
        watchKeyboardEditor(view);
        bindPendingDesktopEditor(view);
        input.refreshLayouts();
        if (injector!=null) try { injector.refreshWindowKeyboard(); }
        catch (RemoteException e) { Log.w("Xdesx","refresh physical keyboard",e); }
    }
    private void bindPendingDesktopEditor(LorieView view) {
        if (!keyboardEditorPending || keyboards.isEmpty() || view==null || !view.hasFocus() ||
                !view.hasWindowFocus() || manualIme!=null) return;
        XdesxWindow active=XdesxWindow.focused();
        if (!keyRoute.bindDesktopEditor(active!=null && active.ownsAndroidEditor(),fullWindow!=null,phoneImeVisible)) return;
        keyboardEditorPending=false;
        view.getContext().getSystemService(android.view.inputmethod.InputMethodManager.class).restartInput(view);
    }
    private void keyboardEnvironmentChanged() {
        keyboardEditorPending=true;
        scheduleKeyboardRefresh();
    }
    @Override public void onInputDeviceAdded(int id) {
        refreshPhysicalPointer(id);
        boolean keyboard=externalKeyboard(id);
        boolean added=keyboard && keyboards.add(id);
        refreshInputDevices();
        if (!keyboard) return;
        if (added && injector!=null) try { injector.xdesxRestorePhoneIme(); }
        catch (RemoteException e) { Log.w("Xdesx","restore external IME",e); }
        if (added) {
            releaseMacKeyboard();
            keyboardEnvironmentChanged();
        }
        else scheduleKeyboardRefresh();
    }
    @Override public void onInputDeviceRemoved(int id) {
        refreshPhysicalPointer(id);
        if (keyboards.remove(id)) {
            scheduleKeyboardRefresh();
            if (keyboards.isEmpty()) syncMacKeyboard();
        }
        refreshInputDevices();
        releasePhoneKeys(id);
    }
    private void refreshInputDevices() {
        if (phoneMode && !hasExternalInput()) {
            stopWindowCapture();
            if (gamePassthrough) setGame(false);
        }
        if (phoneMode && linuxGameCapture && !linuxGameAvailable()) setLinuxGameCapture(false);
        refreshPhoneControls();
    }
    @Override public void onInputDeviceChanged(int id) {
        if (externalKeyboard(id)) onInputDeviceAdded(id); else onInputDeviceRemoved(id);
    }
    private int external = -1;
    private android.widget.LinearLayout column;
    private SurfaceView phoneScreen;
    private PhoneDesktopViewport phoneViewport, carViewport;
    private PhoneDesktopViewport.Scroll desktopScroll;
    private PhoneDesktopViewport.DesktopActions desktopActions;
    private WiredTouch wired;
    private int webWidth,webHeight;
    private boolean remoteAppTouch;
    private void cancelRemoteTouch() {
        if (webTouch!=null) webTouch.cancel();
        if (!remoteAppTouch) return;
        remoteAppTouch=false;
        if (injector!=null) try {
            injector.screenTouch(MotionEvent.ACTION_CANCEL,new int[0],new float[0],new float[0]);
        } catch (RemoteException e) { Log.w("Xdesx","cancel app touch",e); }
    }
    private boolean phoneMode, leavePhoneRequested;
    private int phoneDisplay = -1;
    private int boundPhoneDisplay = Display.INVALID_DISPLAY;
    private int boundWidth, boundHeight;
    private int surfaceChecks;
    private final Runnable verifyPhoneSurface = new Runnable() {
        @Override public void run() {
            if (!phoneMode || carActive || isFinishing() || isDestroyed()) return;
            Display d = displays.getDisplay(phoneDisplay);
            if (d != null && d.getState() == Display.STATE_ON && boundPhoneDisplay == phoneDisplay) return;
            bindPhoneSurface(true);
            if (++surfaceChecks < 3) settingsHandler.postDelayed(this, 300);
        }
    };
    private int returnedViewerTask = -1;
    private boolean returningFromHdmi;
    private final Runnable recoverHiddenController = () -> {
        if (isFinishing() || isDestroyed() || !returningFromHdmi || !phoneMode || output()!=null) return;
        // The virtual X display can own keyboard focus while the phone UI is visible.
        // Only restore the task if Android actually kept its window hidden.
        if (getWindow().getDecorView().getWindowVisibility()!=View.VISIBLE) showPhoneController();
    };
    private final java.util.function.IntPredicate returnViewer = this::returnViewerToPhoneDesktop;

    private boolean returnViewerToPhoneDesktop(int task) {
        if (isFinishing() || isDestroyed() || task<0 || injector==null || displays==null || output()!=null ||
                switching || fullWindow!=null || leavePhoneRequested || casting()) return false;
        if (!phoneMode && (external<=0 || displays.getDisplay(external)!=null)) return false;
        if (returnedViewerTask==task && displays.getDisplay(phoneDisplay)!=null) return true;
        try {
            if (phoneDisplay<0) {
                // The controller's SurfaceView can still be behind the reparented HDMI task.
                // Move the viewer first; phoneSurface attaches the real surface and dimensions.
                android.graphics.Rect bounds=getWindowManager().getCurrentWindowMetrics().getBounds();
                phoneDisplay=injector.createVirtualDisplay(AppDisplay.PHONE_DESKTOP,bounds.width(),
                        bounds.width()>bounds.height()?bounds.height():Math.max(1,bounds.height()/2),160,null,
                        LorieView.fastestRate(getDisplay()));
                ((XdesxApp)getApplication()).phoneDesktopId=phoneDisplay;
                phoneDpi=160;
            }
            if (!injector.movePhoneDesktop(Display.DEFAULT_DISPLAY,phoneDisplay,task)) return false;
            returnedViewerTask=task;
            Log.i("Xdesx","returned HDMI viewer task "+task+" to phone desktop "+phoneDisplay);
            return true;
        } catch(RemoteException | RuntimeException e){Log.w("Xdesx","return displaced viewer",e);return false;}
    }

    private boolean screenPressed, landscapeTrackpad, viewportUsesTrackpad;
    private int lastPhoneRotation=-1;
    private void startPhoneDesktop() {
        if (external >= 0 || phoneMode || output()!=null) return;
        // No injector yet: the desktop starts as soon as one is there, see restorePhoneIfReady
        if (injector==null) { restorePhoneDesktop=true; setup(); return; }
        showPhoneDesktop();
    }
    private void showPhoneDesktop() {
        if (wired!=null) cancelWiredTouch(wired.view);
        phoneMode=true;
        updateDesktopRefresh();
        phoneViewport.reset();
        wakePhone();
        armPhoneTimeout();
        sizePhoneScreen();
        phoneViewport.setVisibility(View.VISIBLE);
        bindPhoneSurface(false);
        if (returningFromHdmi) {
            surfaceChecks = 0;
            settingsHandler.removeCallbacks(verifyPhoneSurface);
            settingsHandler.postDelayed(verifyPhoneSurface, 300);
        }
    }
    private void sizePhoneScreen() {
        WindowMetrics metrics=getWindowManager().getCurrentWindowMetrics();
        android.graphics.Rect bounds=metrics.getBounds();
        boolean side=bounds.width()>bounds.height();
        WindowManager.LayoutParams attrs=getWindow().getAttributes();
        // Both orientations reach into the camera's edge: the controls' rail (landscape) or strip (portrait) sits there
        int cutoutMode=WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        if (attrs.layoutInDisplayCutoutMode!=cutoutMode) {
            attrs.layoutInDisplayCutoutMode=cutoutMode;
            getWindow().setAttributes(attrs);
        }
        android.graphics.Rect camera=new android.graphics.Rect();
        int rotation=getDisplay().getRotation();
        if (lastPhoneRotation!=-1 && rotation!=lastPhoneRotation) {
            phoneViewport.cancelGestures();
            pad.cancel();
            padCycle.finish(true);
            if (games!=null) games.rotated();
        }
        lastPhoneRotation=rotation;
        boolean left=rotation!=Surface.ROTATION_270;
        DisplayCutout cutout=metrics.getWindowInsets().getDisplayCutout();
        if (side && cutout!=null) {
            android.graphics.Rect l=cutout.getBoundingRectLeft(),r=cutout.getBoundingRectRight();
            if (!l.isEmpty() || !r.isEmpty()) {
                left=!l.isEmpty();
                camera.set(left?l:r);
            }
        } else if (cutout!=null) {
            camera.set(cutout.getBoundingRectTop()); // empty without a hole at the top: a plain 44 dp strip
        }
        column.setOrientation(side?android.widget.LinearLayout.HORIZONTAL:android.widget.LinearLayout.VERTICAL);
        // The rail is on a physical edge, independently of the phone language.
        column.setLayoutDirection(side?View.LAYOUT_DIRECTION_LTR:View.LAYOUT_DIRECTION_LOCALE);
        boolean useTrackpad=side && phoneMode && !carActive && landscapeTrackpad;
        if (viewportUsesTrackpad!=useTrackpad) {
            phoneViewport.reset();
            pad.cancel();
            padCycle.finish(true);
            viewportUsesTrackpad=useTrackpad;
            // Keep the desktop surface full-size. Only the active recognizer receives finger events.
            if (useTrackpad) input.restoreFingerCursor();
            phoneViewport.routeToPad(useTrackpad ? pad : null);
        }
        int padVisibility=side && phoneMode && !carActive ? View.GONE : View.VISIBLE;
        if (padVisibility==View.GONE && pad.getVisibility()!=View.GONE) {
            pad.cancel();
            padCycle.finish(true);
        }
        pad.setVisibility(padVisibility);
        // A portrait desktop keeps its half-screen height even while the IME is open.
        if (!side) {
            android.widget.LinearLayout.LayoutParams params=(android.widget.LinearLayout.LayoutParams)phoneViewport.getLayoutParams();
            int height=bounds.height()/2;
            if (params.height!=height) {
                params.height=height;
                phoneViewport.setLayoutParams(params);
            }
        }
        controls.placeToolbar(side,left,camera);
        if(functionKeys!=null)functionKeys.configure(bounds.width()>bounds.height(),panel.isDark());
        updatePanelEnds();
    }
    // Conservative top edge of the panel icons, in desktop UI pixels.
    private static final int PANEL_ICON_TOP = 6;

    // Insets belong to the viewport. Pinch and pan transform only its child SurfaceView.
    private void updatePanelEnds() {
        if (!phoneDesktopActive() || carActive || phoneViewport==null || Build.VERSION.SDK_INT<Build.VERSION_CODES.S) {
            panel.panelEnds(0,0);
            return;
        }
        WindowMetrics metrics=getWindowManager().getCurrentWindowMetrics();
        WindowInsets insets=metrics.getWindowInsets();
        int width=metrics.getBounds().width();
        int[] at=new int[2];
        int span=phoneViewport.getWidth();
        if (span>0) phoneViewport.getLocationInWindow(at);
        else span=width; // First layout will supply the phone toolbar's actual position.
        int y=at[1]+Math.round(PANEL_ICON_TOP*panel.scale/(float)panel.render);
        int reachLeft=cornerReach(insets.getRoundedCorner(RoundedCorner.POSITION_TOP_LEFT),y,width,true);
        int reachRight=cornerReach(insets.getRoundedCorner(RoundedCorner.POSITION_TOP_RIGHT),y,width,false);
        panel.panelEnds(PhoneSlots.panelInset(reachLeft,at[0],panel.render),
                PhoneSlots.panelInset(reachRight,width-at[0]-span,panel.render));
    }
    /** How far the corner's arc reaches in from its edge of the display at height y (window pixels), 0 when the
     *  corner ends above it. */
    @androidx.annotation.RequiresApi(31)
    private static int cornerReach(RoundedCorner corner,int y,int width,boolean left) {
        if (corner==null || corner.getRadius()<=0) return 0;
        int radius=corner.getRadius(),dy=corner.getCenter().y-y;
        if (Math.abs(dy)>=radius) return 0;
        double arc=Math.sqrt((double)radius*radius-(double)dy*dy);
        int edge=left?corner.getCenter().x:width-corner.getCenter().x;
        return (int)Math.ceil(Math.max(0,edge-arc));
    }
    private boolean carActive;
    private boolean phoneVisible, refreshPaused;
    private ICmdEntryInterface refreshServer;

    private void updateDesktopRefresh() {
        if (displays==null || isDestroyed()) return;
        Display phone=displays.getDisplay(Display.DEFAULT_DISPLAY);
        boolean screenOff=phone!=null && (phone.getState()==Display.STATE_OFF ||
                phone.getState()==Display.STATE_DOZE || phone.getState()==Display.STATE_DOZE_SUSPEND);
        boolean paused=phoneMode && !carActive && (!phoneVisible || screenOff) && output()==null;
        ICmdEntryInterface server=MainActivity.verifiedServer;
        if (screenOff && games != null) games.pause();
        if (paused) {
            stopWindowCapture();
            if (gamePassthrough) setGame(false);
        }
        if (paused && linuxGameCapture) setLinuxGameCapture(false);
        if (refreshPaused!=paused || refreshServer!=server) {
            refreshPaused=paused;
            // ponytail: 5 fps hidden, keeps programs alive and their windows current; 1 if it shows on the battery
            LorieView.hideDesktop(paused?5:0);
            for (XdesxWindow window:windows.values()) window.setRefreshPaused(paused);
            ScreenShareActivity.setDesktopMediaPaused(paused);
            refreshServer=null;
            if (server!=null) try {
                server.setDesktopRefreshPaused(paused);
                refreshServer=server;
            } catch (RemoteException e) { Log.w("Xdesx","set desktop refresh",e); }
        }
    }

    @Override protected void onStart() {
        super.onStart();
        phoneVisible=true;
        updateDesktopRefresh();
    }

    @Override protected void onStop() {
        phoneVisible=false;
        updateDesktopRefresh();
        super.onStop();
    }

    void updateCarSurface() {
        XdesxApp app = (XdesxApp)getApplication();
        if (isFinishing() || isDestroyed() || injector == null || displays == null) return;
        if (app.carSurface != null && app.carSurface.isValid() && output() == null && (external < 0 || external == phoneDisplay)) {
            boundPhoneDisplay = Display.INVALID_DISPLAY;
            if (wired!=null) cancelWiredTouch(wired.view);
            setCarViewport(app.carViewport());
            carActive = true;
            AudioRoute.get(this).setCar(true);
            phoneMode = true;
            phoneViewport.cancelGestures();
            phoneViewport.setVisibility(View.GONE);
            sizePhoneScreen();
            LorieView.clearPhoneOutput(); // the car shows the display itself
            desktopSurface(app.carSurface, app.carWidth, app.carHeight);
        } else if (carActive) {
            setCarViewport(null);
            carActive = false;
            AudioRoute.get(this).setCar(false);
            if (!phoneMode) return;
            try { if (phoneDisplay >= 0) { injector.setVirtualDisplaySurface(phoneDisplay, null); } }
            catch (RemoteException e) { Log.w("Xdesx","detach car surface",e); }
            sizePhoneScreen();
            phoneViewport.setVisibility(View.VISIBLE);
            phoneScreen.requestLayout();
            bindPhoneSurface(false);
        }
        updateDesktopRefresh();
    }

    private void setCarViewport(PhoneDesktopViewport next) {
        if (carViewport==next && (next==null || next.bound())) return;
        if (carViewport!=null) carViewport.unbind();
        carViewport=next;
        if (next!=null) next.bind(this::touchPhoneScreen,desktopScroll,desktopActions);
    }

    private void cancelDesktopGestures() {
        if (phoneViewport!=null) phoneViewport.cancelGestures();
        if (carViewport!=null) carViewport.cancelGestures();
        cancelRemoteTouch();
        if (wired!=null) cancelWiredTouch(wired.view);
    }

    boolean wiredTouch(LorieView view,MotionEvent event) {
        if (phoneMode || casting() || switching || gamePassthrough || linuxGameCapture || fullWindow!=null ||
                external<=0 || view.getDisplay()==null || view.getDisplay().getDisplayId()!=external) return false;
        if (event.getActionMasked()==MotionEvent.ACTION_DOWN) {
            if (view!=DesktopInput.view()) return false;
            if (wired!=null && wired.view!=view) cancelWiredTouch(wired.view);
            if (wired==null && !TargetDisplay.isReal(view.getDisplay())) return false;
            if (wired==null) wired=new WiredTouch(view,this::touchPhoneScreen,desktopScroll,desktopActions);
        }
        if (wired==null || wired.view!=view) return false;
        wired.dispatch(event);
        return true;
    }

    void cancelWiredTouch(LorieView view) {
        if (wired!=null && wired.view==view) {
            wired.close();
            wired=null;
        }
    }
    private void bindPhoneSurface(boolean force) {
        if (!phoneMode || carActive || injector == null || isFinishing() || isDestroyed() ||
                phoneScreen == null || !phoneScreen.isShown()) return;
        SurfaceHolder holder = phoneScreen.getHolder();
        Surface surface = holder.getSurface();
        if (!surface.isValid()) return;
        android.graphics.Rect frame = holder.getSurfaceFrame();
        int width = frame.width(), height = frame.height();
        if (width <= 0 || height <= 0) return;
        LorieView.preferDesktopRate(surface, getDisplay(), phoneDisplay);
        // An Android app full screen on the phone desktop is only on its virtual display: then SurfaceFlinger
        // composites that display into phoneScreen as before. Otherwise the renderer draws into phoneScreen itself.
        boolean direct = fullWindow == null;
        int hint = phoneTransformHint();
        if (!force && phoneDisplay >= 0 && boundPhoneDisplay == phoneDisplay &&
                width == boundWidth && height == boundHeight && direct == boundDirect && hint == boundHint) return;
        if (!direct) LorieView.clearPhoneOutput(); // the renderer lets go of it first
        desktopSurface(direct ? phoneSink(width, height) : surface, width, height);
        if (phoneMode && phoneDisplay >= 0 && !carActive) {
            boundPhoneDisplay = phoneDisplay;
            boundWidth = width;
            boundHeight = height;
            boundDirect = direct;
            boundHint = hint;
            if (direct) LorieView.setPhoneOutput(surface, hint, phoneDisplay, width, height);
        }
    }
    private boolean boundDirect, hintWatched;
    private int boundHint;
    private android.media.ImageReader phoneSink;
    /** The phone desktop display's output while its picture goes straight to phoneScreen. It keeps the display on, so
     *  MainActivity stays resumed with its input and focus; SurfaceFlinger composites into it only when something
     *  there changes, and the renderer no longer draws there. Frames are dropped as they come. */
    private Surface phoneSink(int width, int height) {
        if (phoneSink == null || phoneSink.getWidth() != width || phoneSink.getHeight() != height) {
            android.media.ImageReader old = phoneSink;
            phoneSink = android.media.ImageReader.newInstance(width, height, android.graphics.PixelFormat.RGBA_8888, 2,
                    android.hardware.HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE);
            phoneSink.setOnImageAvailableListener(r -> {
                try (android.media.Image image = r.acquireLatestImage()) { /* dropped */ }
                catch (RuntimeException e) { Log.w("Xdesx", "phone desktop sink", e); }
            }, settingsHandler);
            if (old != null) settingsHandler.postDelayed(old::close, 1000); // once the display has moved to the new one
        }
        return phoneSink.getSurface();
    }
    /** What the system wants buffers on phoneScreen turned by; the renderer draws pre-rotated for it. */
    private int phoneTransformHint() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return 0;
        android.view.AttachedSurfaceControl root = phoneScreen.getRootSurfaceControl();
        if (root == null) return 0;
        if (!hintWatched) {
            // A half turn between the two landscapes keeps the size: nothing else says the picture must turn
            root.addOnBufferTransformHintChangedListener(h -> bindPhoneSurface(false));
            hintWatched = true;
        }
        return root.getBufferTransformHint();
    }
    private void desktopSurface(Surface surface,int width,int height) {
        if (!phoneMode || injector==null || isFinishing() || isDestroyed()) return;
        try {
            if (phoneDisplay<0) {
                // At the panel's fastest rate: a virtual display defaults to 60 Hz, and the desktop inside it follows its display.
                // Not the frame rate limit: the display keeps its rate for life and the limit may be raised later; the
                // limit is applied by the X server's pacing and phoneScreen's vote (capDesktop).
                phoneDisplay=injector.createVirtualDisplay(AppDisplay.PHONE_DESKTOP,width,height,160,surface,
                        LorieView.fastestRate(getDisplay()));
                ((XdesxApp)getApplication()).phoneDesktopId=phoneDisplay;
                phoneDpi=160;
                place();
            } else {
                // The density stays what it is: applyDisplay sets this screen's (phoneDensity) once its values are loaded
                injector.resizeVirtualDisplay(phoneDisplay,width,height,phoneDpi,surface);
                place();
                applyDisplay();
            }
        } catch (RuntimeException | RemoteException e) {
            error(e.toString());
            // A lost Surface is replaceable. Keep the X server and its clients alive.
            hidePhoneDesktop(false);
            place();
        }
    }
    /** The phone desktop display's density, and the output it was last given (null once detached): a density change
     *  must hand the same output back, VirtualDisplay has no resize without one. */
    private int phoneDpi=160;
    /** 160 while the X desktop is shown there (MainActivity and its LorieView lay out as always). While an Android
     *  app is fullscreen there, the screen's 160 x UI / render, so the app is the X desktop's logical size. MainActivity
     *  is behind it then: an invisible activity is not sent the change, and it takes density changes in place anyway. */
    private int phoneDensity() {
        XdesxWindow w=fullWindow;
        return w!=null && !w.mac() && external>=0 && external==phoneDisplay ? w.fullscreenDpi() : 160;
    }
    private void applyPhoneDensity(int dpi) {
        if (dpi==phoneDpi || phoneDisplay<0 || injector==null) return;
        try {
            // Only the density: the display keeps its size and whatever output it has (the direct-drawing sink, the
            // phone surface while an app is fullscreen, the car's). A failure leaves phoneDpi, so the next try repeats.
            injector.setVirtualDisplayDensity(phoneDisplay,dpi);
            phoneDpi=dpi;
            Log.i("Xdesx","phone desktop density "+dpi);
        } catch (RemoteException | RuntimeException e) { Log.w("Xdesx","phone desktop density",e); }
    }
    /** Every Android app's density from this screen's UI size and render %: windows in X pixels, fullscreen in the
     *  screen's (on HDMI through HdmiScale, on the phone desktop's display here). */
    private void appDensity() {
        int dpi=Math.round(160*panel.scale/100f);
        for (XdesxWindow w:windows.values()) w.density(dpi,panel.render);
        applyPhoneDensity(phoneDensity());
    }
    private boolean directFinger;
    private LorieView fingerView;
    private boolean fingerDragging;

    private LorieView mapFinger(float x,float y) {
        if (!touchDesktop() || fullWindow!=null || gamePassthrough || linuxGameCapture) return null;
        if (!phoneMode && !casting() && wired!=null) return input.mapLocalPoint(wired.view,x,y);
        // A phone/car viewport is local to the visible surface. Insets have already been removed.
        View surface=carActive ? carViewport : phoneScreen;
        int width=casting()?webWidth:surface==null?0:surface.getWidth();
        int height=casting()?webHeight:surface==null?0:surface.getHeight();
        return width>0 && height>0 ? input.mapPoint(external,width,height,x,y) : null;
    }

    private int phoneScrollDisplay=Display.INVALID_DISPLAY;
    private XdesxWindow phoneScrollWindow;

    private boolean phoneDesktopActive() {
        return phoneMode && !switching && external>=0 && external==phoneDisplay;
    }

    private boolean touchDesktop() {
        return !switching && (phoneDesktopActive() || casting() || wired!=null);
    }
    private boolean beginPhoneScroll(float x,float y) {
        if (!touchDesktop()) return true;
        if (fullWindow!=null && (fullWindow.androidEditor() || !ScreenShareActivity.beginPictureScroll(
                external,x,y,null))) return false;
        if (fullWindow==null && !placePhonePointer(x,y)) return true; // Consume a swipe beginning on the border.
        phoneScrollDisplay=external;
        phoneScrollWindow=fullWindow;
        return true;
    }

    private boolean placePhonePointer(float x,float y) {
        if (directFinger) {
            // Track the original view, independently of which device last moved the cursor.
            if (fingerView==null || mapFinger(x,y)!=fingerView) return false;
            fingerView.sendMouseEvent(input.desktopX(),input.desktopY(),com.termux.x11.input.InputStub.BUTTON_UNDEFINED,false,false);
            return true;
        }
        Display d=displays.getDisplay(external);
        if (d==null) return false;
        android.graphics.Point size=outputSize(d);
        return input.warpToDisplayPoint(external,size.x,size.y,x,y,false);
    }

    private void movePhoneScroll(float dx,float dy) {
        if (!touchDesktop() || external!=phoneScrollDisplay || fullWindow!=phoneScrollWindow) return;
        float density=casting()?WirelessDisplay.get(this).webScale():wired!=null?wired.density:
                carViewport!=null?carViewport.getResources().getDisplayMetrics().density:getResources().getDisplayMetrics().density;
        float step=Tuning.SCROLL_STEP_DP*density;
        // ViewportGestures delivers raw finger travel, unlike the already signed Touchpad output.
        float sign=pad.tuning().scrollSign();
        float horizontal=sign*dx/step, vertical=sign*dy/step;
        if (phoneScrollWindow!=null) {
            ScreenShareActivity.scrollPicture(external,horizontal,vertical,null);
        } else {
            input.scrollFine(vertical,horizontal,Input.WHEEL);
        }
    }

    private void endPhoneScroll() {
        if (phoneScrollWindow!=null) ScreenShareActivity.endPictureScroll(phoneScrollDisplay);
        phoneScrollWindow=null;
        phoneScrollDisplay=Display.INVALID_DISPLAY;
    }
    /** A browser's mouse, 0 to 1 across and down the picture. Over the X desktop the browser shows its own pointer. */
    private void browserPointer(float x,float y) {
        Display d=casting() && !switching && !gamePassthrough ? displays.getDisplay(external) : null;
        if (d==null) return;
        android.graphics.Point size=outputSize(d);
        float px=x*(size.x-1), py=y*(size.y-1);
        if (fullWindow==null) {
            // Only once the desktop's cursor is out of the picture
            if (input.warpToDisplayPoint(external,size.x,size.y,px,py,true)) WirelessDisplay.get(this).pointerInPicture(false);
            return;
        }
        WirelessDisplay.get(this).pointerInPicture(true);
        if (fullWindow.androidEditor()) nativeInput(5,x,y);
        else ScreenShareActivity.picturePointer(external,px,py,null);
    }
    private WebTouch webTouch;
    /** Fingers on a browser's page, 0 to 1 across and down the picture. No fingers: the gesture is over. */
    private void browserTouches(int action,int[] ids,float[] x,float[] y) {
        if (games != null && games.mappedTouch()) return;
        Display d=ids.length>0 && casting() && !switching && !gamePassthrough ? displays.getDisplay(external) : null;
        if (d==null) { cancelRemoteTouch(); return; }
        android.graphics.Point size=outputSize(d);
        if (action==MotionEvent.ACTION_DOWN) {
            webWidth=size.x;
            webHeight=size.y;
        } else if (webWidth!=size.x || webHeight!=size.y) {
            cancelRemoteTouch();
            return;
        }
        for (int i=0; i<ids.length; i++) { x[i]*=size.x-1; y[i]*=size.y-1; }
        if (webTouch.onPicture() && fullWindow!=null && fullWindow.androidEditor()) {
            // An Android app gets the fingers themselves, pinches and all
            webTouch.cancel();
            try {
                if (injector!=null) {
                    injector.screenTouch(action,ids,x,y);
                    remoteAppTouch=action!=MotionEvent.ACTION_UP && action!=MotionEvent.ACTION_CANCEL;
                }
            }
            catch(RemoteException e) { error(e.toString()); }
            return;
        }
        Tuning like=pad.tuning();
        like.rightDrag=padRightDrag(0);
        like.systemPointerAcceleration=padUsesSystemCurve();
        webTouch.touch(action,ids,x,y,WirelessDisplay.get(this).webScale(),like);
    }
    private void touchPhoneScreen(int action,float x,float y) {
        if (games != null && games.mappedTouch()) return;
        if (fingerDragging) {
            if (action==MotionEvent.ACTION_CANCEL || mapFinger(x,y)!=fingerView) action=MotionEvent.ACTION_CANCEL;
            fingerView.dragFinger(action,input.desktopX(),input.desktopY());
            fingerDragging=action==MotionEvent.ACTION_MOVE;
            return;
        }
        if (action==MotionEvent.ACTION_CANCEL && screenPressed) {
            input.button(1,false);
            screenPressed=false;
            return;
        }
        if (!touchDesktop()) return;
        if (fullWindow!=null) {
            if (injector!=null) try {
                injector.screenTouch(action,new int[]{0},new float[]{x},new float[]{y});
            } catch(RemoteException e){error(e.toString());}
        } else if (action==MotionEvent.ACTION_DOWN || screenPressed) {
            boolean placed=placePhonePointer(x,y);
            if (action==MotionEvent.ACTION_DOWN && !placed) return;
            if (action==MotionEvent.ACTION_DOWN) {input.button(1,true);screenPressed=true;}
            if (action==MotionEvent.ACTION_UP) {input.button(1,false);screenPressed=false;}
        }
    }
    private IInjector injector;
    private DesktopConnection connection;
    private boolean restorePhoneDesktop;
    private int controllerFailures;

    private final class DesktopConnection implements ServiceConnection {
        Boolean viaShizuku;
        IBinder binder;
        final IBinder.DeathRecipient died=() -> settingsHandler.post(this::lost);

        public void onServiceConnected(ComponentName name, IBinder service) {
            if (connection!=this || isFinishing() || isDestroyed() || binder==service) return;
            IInjector next=IInjector.Stub.asInterface(service);
            try {
                service.linkToDeath(died,0);
                binder=service;
                next.attach(fullscreenEvents,getPackageName());
            } catch(RemoteException e) {
                lost();
                return;
            }
            controllerFailures=0;
            injector=next;
            AudioRoute.get(XdesxActivity.this).attachInjector(next);
            ((XdesxApp)getApplication()).clipboardInjector(next);
            updateCarSurface();
            attachRotation();
            place();
            restorePhoneIfReady();
            routeDesktop();
            syncDesktopKeys();
            keyboardEnvironmentChanged();
        }

        public void onServiceDisconnected(ComponentName name) { lost(); }

        void close() {
            if (binder!=null && binder.isBinderAlive()) {
                try { binder.unlinkToDeath(died,0); }
                catch (NoSuchElementException ignored) { /* Already detached. */ }
            }
            if (viaShizuku!=null) AppSession.get(XdesxActivity.this).closeDesktopController(this,viaShizuku);
        }

        void lost() {
            if (connection!=this || isFinishing() || isDestroyed()) return;
            connection=null;
            injector=null;
            close();
            AudioRoute.get(XdesxActivity.this).detachInjector();
            ((XdesxApp)getApplication()).clipboardInjector(null);
            desktopNative=false;
            MainActivity.xdesxHardwareCursor(false);
            syncDesktopKeys();
            capture();
            if (phoneResumed) {
                AppSession.get(XdesxActivity.this).activateIfPaired();
                if (++controllerFailures<=3) settingsHandler.postDelayed(activationChanged,500L*controllerFailures);
            }
        }
    }

    private void restorePhoneIfReady() {
        if (!restorePhoneDesktop || !phoneResumed || injector==null) return;
        restorePhoneDesktop=false;
        if (output()==null) startPhoneDesktop();
    }
    private XdesxPhoneControls controls;
    private TouchpadView pad;
    private PhoneFunctionKeys functionKeys;
    private View blankScreen;
    private boolean loginEditorFocused() {
        XdesxWindow target=phoneInputTarget();
        return target!=null && target.loginEditor() && (target==fullWindow || target.ownsAndroidEditor());
    }

    private void functionKey(int scan,boolean down) {
        if (loginEditorFocused()) return;
        keysIn.key(scan,down);
    }
    /** A key of the phone's own key row (Esc, Tab, arrows, a latched modifier), to wherever the content is. */
    private void phoneKey(int key,boolean down) {
        if (external<0 || switching || gamePassthrough) return;
        XdesxWindow target=phoneInputTarget();
        if (target!=null && target.loginEditor()) return;
        int scan=Router.scan(key);
        if (target!=null && target.mac() && (key==scan ? ScreenShareActivity.sendScan(phoneInputDisplay(target),scan,down) :
                ScreenShareActivity.sendMacKey(phoneInputDisplay(target),Router.macScan(key),down))) return;
        // Ctrl stays down here while another key of the row that is Ctrl here holds it
        if(!down && keysIn.holdsScan(scan)) return;
        if(!nativeInput(4,scan,down?1:0)) input.key(scan,down);
    }
    private void phoneTapKey(int scan) {
        if (switching || gamePassthrough) return;
        XdesxWindow target=phoneInputTarget();
        if (target!=null && target.loginEditor()) return;
        if (target!=null && target.mac() && ScreenShareActivity.sendScan(phoneInputDisplay(target),scan,true)) {
            ScreenShareActivity.sendScan(phoneInputDisplay(target),scan,false);
        } else if (!nativeInput(4,scan,1)) input.tapKey(scan);
        else nativeInput(4,scan,0);
    }

    /** The content in front is a whole desktop (X, a Mac), not one app's window. */
    private boolean contentDesktop() {
        XdesxWindow w=phoneInputTarget();
        return w==null || !w.androidEditor();
    }
    /** Another screen is there to switch to: a second display, a cast or the car. */
    private boolean secondScreen() {
        if (displays==null) return false;
        int real=0;
        for (Display d:displays.getDisplays()) if (TargetDisplay.isReal(d)) real++;
        return real>1 || (castDisplay>0 && !casting()) || carActive;
    }
    private boolean windowCycleAvailable() {
        // The X window list also includes windowed Android apps.
        return external>0 && !switching && fullWindow==null && !gamePassthrough
            && ((XdesxApp)getApplication()).desktopVisible(external);
    }
    private void cycleWindows(int arg) {
        boolean available=windowCycleAvailable();
        if (!available || arg==0) padCycle.finish(!available);
        else padCycle.step(-arg); // Match the viewport: swipe left to select the next X window.
    }
    /** Four fingers up: the window list, up for a moment and let go again (CYCLE_SHOW_MS). */
    private void peekWindows() {
        if (!windowCycleAvailable()) { padCycle.finish(true); return; }
        padCycle.show();
    }

    /**
     * What xdesx itself does with a semantic action (INPUT.md §3.4). The Router sends keys to a whole desktop and asks
     * here for everything else; every outcome is PadActions', so no gesture can fall through a switch and do nothing.
     */
    private void shellAction(int action,int arg) {
        switch (PadActions.plan(action,arg,contentDesktop(),secondScreen())) {
            case PadActions.WINDOW_STEP: cycleWindows(arg); break;
            case PadActions.WINDOW_LIST: peekWindows(); break;
            case PadActions.SHOW_DESKTOP: if(windowCapture!=null) stopWindowCapture(); break;
            case PadActions.BACK: phoneTapKey(158); break; // Android's own Back, as the key an app understands
            case PadActions.LEAVE_CONTENT: if(fullWindow!=null && !switching) fullWindow.stop(); break;
            case PadActions.SCREEN_STEP:
                // SHORTCUTS.md §5 still marks screen switching as planned: one content screen is all this shell has
                Log.i("Xdesx","switch screen "+(arg>0?"next":"previous")+": no second content screen");
                break;
            default: break;
        }
    }
    /** The window list let go without switching (Esc): the fingers that asked for it are long gone. */
    private final Runnable cycleLetGo=() -> { padCycle.finish(true); viewportCycle.finish(true); };
    private void phoneText(String s) {
        if (loginEditorFocused() || switching || gamePassthrough) return;
        if(shortcutText(s))return;
        if(functionKeys!=null)functionKeys.chordUsed();
        XdesxWindow target=phoneInputTarget();
        if (target!=null && target.loginEditor()) return;
        int display=phoneInputDisplay(target);
        if (target!=null && target.mac() && ScreenShareActivity.sendText(display,s)) return;
        if (target==null) input.text(s);
        else try {
            if (injector!=null) injector.xdesxWindowText(target.displayId(),s);
        } catch(RemoteException e) { error(e.toString()); }
    }
    private boolean shortcutText(String value) {
        if(functionKeys==null || !functionKeys.shortcutArmed() || value.length()!=1)return false;
        char c=Character.toLowerCase(value.charAt(0));
        String[] rows={"1234567890-=","qwertyuiop[]","asdfghjkl;'","zxcvbnm,./"," "};
        int[] first={2,16,30,44,57};
        for(int i=0;i<rows.length;i++){
            int index=rows[i].indexOf(c);
            if(index<0)continue;
            int scan=first[i]+index;
            functionKey(scan,true);functionKey(scan,false);functionKeys.chordUsed();return true;
        }
        return false;
    }
    private boolean xFullscreen, xHold, phoneResumed, touching, waking;
    private int idleMinutes;
    private float previousBrightness;

    private void updateCaptureSource() {
        if (recorder == null || isDestroyed()) return;
        // Only a dedicated surface or the receiver encoder owns all the pixels we want.
        // Never sample the controller window, the phone display, or a base layer without its children.
        SurfaceView source = null;
        int target = external;
        if (switching || carActive || external <= 0 || external != geometryDisplay ||
                (fullWindow != null && (fullWindow.mac() || recordableWindow <= 0 || recordableWindow != fullWindow.displayId()))) {
            target = -1;
        } else if (!casting()) {
            if (phoneMode && fullWindow != null) source = phoneScreen;
            else if (fullWindow == null && runtime != null) {
                SurfaceView candidate = phoneMode ? phoneScreen : DesktopInput.view();
                if (candidate != null && (!runtime.hasWindowLayers() || SurfaceProbe.xRenderReady(candidate)))
                    source = candidate;
            }
            if (source == null) target = -1;
        }
        recorder.source(target,source);
    }

    private String gameIdentity() {
        return fullWindow != null ? fullWindow.sizeIdentity() : linuxApp;
    }

    private boolean gamesAvailable() {
        return external > 0 && external == geometryDisplay && injector != null && !switching && !carActive &&
                !gamePassthrough && windowCapture == null && (fullWindow == null || !fullWindow.mac());
    }

    private void openGameControls(boolean custom) {
        if (!gamesAvailable() || (!custom && fullWindow == null)) return;
        pad.cancel();
        cancelDesktopGestures();
        functionKeys.release();
        if (functionKeys.getVisibility() == View.VISIBLE) functionKeys.toggle();
        getWindow().getInsetsController().hide(WindowInsets.Type.ime());
        if (!phoneMode && getResources().getConfiguration().orientation != android.content.res.Configuration.ORIENTATION_LANDSCAPE)
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        games.open(phoneMode ? phoneViewport : pad,phoneMode,custom,injector,external,fullWindow,
                gameIdentity(),geometryWidth,geometryHeight);
    }

    private void refreshPhoneControls() {
        if (games != null && games.active()) {
            if (!gamesAvailable()) games.exit();
            else games.sync(injector,external,fullWindow,gameIdentity(),geometryWidth,geometryHeight);
        }
        updateCaptureSource();
        updateFullscreenPad();
        boolean fullscreen = fullWindow != null || xFullscreen;
        WirelessDisplay.get(this).setWebFullscreen(fullscreen);
        if (controls != null) controls.update(panel, fullscreen, fullWindow != null,
                (fullWindow != null && (!phoneMode || hasExternalInput())) ||
                        phonePassthroughTarget()!=null || windowCapture!=null || linuxGameAvailable() || linuxGameCapture,
                gamePassthrough || windowCapture!=null || linuxGameCapture, phoneImeVisible, idleMinutes);
        if (pad != null && panel != null) pad.desktopAppearance(panel.isDark());
        if(functionKeys!=null)functionKeys.configure(getResources().getConfiguration().orientation==android.content.res.Configuration.ORIENTATION_LANDSCAPE,panel.isDark());
    }

    private void armPhoneTimeout() {
        settingsHandler.removeCallbacks(dimPhone);
        if (!phoneMode && phoneResumed && external >= 0 && !touching && !phoneImeVisible && idleMinutes > 0 &&
                blankScreen.getVisibility() != View.VISIBLE)
            settingsHandler.postDelayed(dimPhone, idleMinutes * 60000L);
    }

    private final Runnable dimPhone = new Runnable() {
        public void run() {
            if (phoneMode || !phoneResumed || touching || phoneImeVisible || external < 0) return;
            if (loginEditorFocused() || activation != null || controls.showing()) { armPhoneTimeout(); return; }
            WindowManager.LayoutParams attrs = getWindow().getAttributes();
            previousBrightness = attrs.screenBrightness;
            blankScreen.setVisibility(View.VISIBLE);
            attrs.screenBrightness = WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_OFF;
            getWindow().setAttributes(attrs);
        }
    };

    void wakePhone() {
        if (blankScreen == null || blankScreen.getVisibility() != View.VISIBLE) return;
        WindowManager.LayoutParams attrs = getWindow().getAttributes();
        attrs.screenBrightness = previousBrightness;
        getWindow().setAttributes(attrs);
        blankScreen.setVisibility(View.GONE);
    }

    @Override public void onConfigurationChanged(android.content.res.Configuration config) {
        super.onConfigurationChanged(config);
        if (panel != null) {
            Style.applyAppearance(this, panel.isDark());
            applyControllerTheme();
        }
        if (controls!=null) sizePhoneScreen();
        refreshPhoneControls();
        if(panel!=null)panel.publish();
    }
    private void applyControllerTheme() {
        setTheme(Style.dark ? com.termux.x11.app.R.style.XdesxController : com.termux.x11.app.R.style.XdesxControllerLight);
    }
    private void lockPhoneOrientation(boolean landscape) {
        setRequestedOrientation(landscape ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                : ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
        getSharedPreferences("xdesx-phone", MODE_PRIVATE).edit()
                .putBoolean("locked-landscape", landscape).apply();
    }

    @Override public void onCreate(Bundle saved) {
        applyControllerTheme();
        super.onCreate(saved);
        boolean startsLandscape = getResources().getConfiguration().orientation ==
                android.content.res.Configuration.ORIENTATION_LANDSCAPE;
        lockPhoneOrientation(getSharedPreferences("xdesx-phone", MODE_PRIVATE)
                .getBoolean("locked-landscape", startsLandscape));
        hdmiRotation=new HdmiRotation(this);
        ((XdesxApp)getApplication()).observeDesktop(() -> { syncDesktopKeys(); updateDesktopRefresh(); });
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().getDecorView().setSystemUiVisibility(5894);
        android.widget.FrameLayout layout=new android.widget.FrameLayout(this);
        column=new android.widget.LinearLayout(this) {
            @Override protected void onMeasure(int widthSpec,int heightSpec) {
                // A cold HDMI handoff can hide the portrait viewport in the same pass
                // as rotation. Give the landscape child a definite width on that pass
                // instead of relying on a second, weighted measurement.
                boolean side=getOrientation()==HORIZONTAL;
                LayoutParams touch=(LayoutParams)pad.getLayoutParams();
                LayoutParams screen=(LayoutParams)phoneViewport.getLayoutParams();
                int width=side ? Math.max(0,MeasureSpec.getSize(widthSpec)-controls.railWidth()) : LayoutParams.MATCH_PARENT;
                touch.width=screen.width=width;
                touch.weight=side?0:1;
                touch.height=side?LayoutParams.MATCH_PARENT:0;
                if (side) screen.height=LayoutParams.MATCH_PARENT;
                super.onMeasure(widthSpec,heightSpec);
            }
            @Override protected void onLayout(boolean changed,int l,int t,int r,int b) {
                // A cold wired start shows the portrait phone viewport for ~0.1 s, then hands off to HDMI. When
                // the pad turns visible between this pass's measure and layout, it is placed with its portrait
                // size (1440x1435 on a 3200x1440 screen) and nothing asks for another pass: measure again here.
                int width=Math.max(0,r-l-controls.railWidth());
                for (int i=0;i<2;i++) {
                    View v=i==0?pad:phoneViewport;
                    if (getOrientation()!=HORIZONTAL || v.getVisibility()==GONE ||
                            (v.getMeasuredWidth()==width && v.getMeasuredHeight()==b-t)) continue;
                    Log.i("Xdesx","landscape remeasure "+v.getMeasuredWidth()+"x"+v.getMeasuredHeight()+" -> "+width+"x"+(b-t));
                    forceLayout();
                    measure(MeasureSpec.makeMeasureSpec(r-l,MeasureSpec.EXACTLY),MeasureSpec.makeMeasureSpec(b-t,MeasureSpec.EXACTLY));
                    break;
                }
                super.onLayout(changed,l,t,r,b);
            }
        };
        column.setOrientation(android.widget.LinearLayout.VERTICAL);
        layout.addView(column,new android.widget.FrameLayout.LayoutParams(-1,-1));
        desktopScroll=new PhoneDesktopViewport.Scroll() {
            public boolean begin(float x,float y) {return beginPhoneScroll(x,y);}
            public void move(float dx,float dy) {movePhoneScroll(dx,dy);}
            public void end() {endPhoneScroll();}
        };
        desktopActions=new PhoneDesktopViewport.DesktopActions() {
            public boolean fingerDown(float x,float y,float pixelsPerDp) {
                fingerView=mapFinger(x,y);
                if (fingerView==null) return false;
                directFinger=true;
                input.fingerCursor(fingerView);
                fingerView.probeFinger(input.desktopX(),input.desktopY(),pixelsPerDp);
                return true;
            }
            public int fingerTarget() {
                return fingerView==null ? 0 : fingerView.fingerTarget();
            }
            public boolean fingerPress(boolean drag,float x,float y) {
                if (fingerView==null || mapFinger(x,y)!=fingerView) return false;
                fingerDragging=drag;
                fingerView.pressFinger(drag,input.desktopX(),input.desktopY());
                return true;
            }
            public void fingerEnd() {
                if (fingerDragging) fingerView.dragFinger(MotionEvent.ACTION_CANCEL,0,0);
                fingerDragging=directFinger=false;
                fingerView=null;
            }
            public boolean available(){return touchDesktop() && (fullWindow==null || macStreamPad());}
            public boolean canCycle(){return touchDesktop() && fullWindow==null;}
            public void contextClick(float x,float y){
                if (!touchDesktop()) return;
                if (fullWindow==null) {
                    if (placePhonePointer(x,y)) input.click(3);
                } else if (!fullWindow.androidEditor()) {
                    ScreenShareActivity.pictureContextClick(external,x,y,null);
                }
            }
            public void cycle(int direction){
                viewportCycle.step(direction);
            }
            public void finishCycle(boolean cancel){
                viewportCycle.finish(cancel);
            }
        };
        phoneViewport=new PhoneDesktopViewport(this);
        phoneViewport.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->{
            if ((l!=ol || t!=ot || r!=or) && phoneDesktopActive()) updatePanelEnds();
        });
        phoneViewport.bind(this::touchPhoneScreen,desktopScroll,desktopActions);
        phoneScreen=phoneViewport.screen;
        phoneViewport.setVisibility(View.GONE);
        column.addView(phoneViewport,new android.widget.LinearLayout.LayoutParams(-1,0));
        phoneScreen.getHolder().addCallback(new SurfaceHolder.Callback(){
            public void surfaceCreated(SurfaceHolder h) {}
            public void surfaceChanged(SurfaceHolder h,int format,int w,int height){bindPhoneSurface(true);}
            public void surfaceDestroyed(SurfaceHolder h){
                LorieView.clearPhoneOutput(); // the renderer lets go before it is gone
                input.restoreFingerCursor();
                phoneViewport.cancelGestures();
                if(screenPressed){input.button(1,false);screenPressed=false;}
                int attached = boundPhoneDisplay;
                boundPhoneDisplay = Display.INVALID_DISPLAY;
                if(!carActive && attached>=0 && attached==phoneDisplay && injector!=null) try { injector.setVirtualDisplaySurface(phoneDisplay,null); }
                catch(RemoteException | RuntimeException e){Log.w("Xdesx","detach phone surface",e);}
            }
        });
        GestureOutput padOutput=new GestureOutput() {
            @Override public void action(int action,int arg) {
                if (action != Input.SWITCH_APP && action != Input.OVERVIEW && action != Input.HOME) {
                    padIn.action(action,arg);
                    return;
                }
                // A step and its eventual release must go to the same desktop.
                if (action == Input.SWITCH_APP && padIn.boundTo() != null) {
                    padIn.action(action,arg);
                    return;
                }
                if (switching || gamePassthrough || external < 0) return;
                XdesxWindow target = phoneInputTarget();
                if (target != null && !target.androidEditor()) {
                    ScreenShareInput mac = ScreenShareActivity.padTarget(phoneInputDisplay(target));
                    if (mac != null) padIn.desktopGesture(mac,action,arg);
                } else if (fullWindow == null) {
                    padCycle.finish(true);
                    padIn.desktopGesture(input,action,arg);
                } else padIn.action(action,arg);
            }
            public void move(int x,int y) {
                gestureMove(x,y);
            }
            public void button(int b,boolean down) {
                padIn.button(b,down);
                if(down)padButtons|=1<<b;else padButtons&=~(1<<b);
                if(padButtons==0)updateFullscreenPad();
            }
            public void scroll(int phase,float x,float y) {
                if (!gestureInput(3,x,y)) input.scrollFine(y,x,phase);
            }
        };
        pad=new TouchpadView(this);
        pad.bind(padOutput, this::padUsesSystemCurve, this::padRightDrag);
        webTouch=new WebTouch(padOutput,this::touchPhoneScreen,desktopScroll,desktopActions);
        column.addView(pad,new android.widget.LinearLayout.LayoutParams(-1,0,1));
        mouse=new KeyInputView(this);
        mouse.bind(new KeyInputView.Sink() {
            public void text(String s) { phoneText(s); }
            public void tapKey(int scan) {
                if (loginEditorFocused() || switching || gamePassthrough) return;
                keysIn.tapKey(scan);
                if(functionKeys!=null)functionKeys.chordUsed();
            }
            public void mouseMove(float dx,float dy) {
                float gain=panel==null?1f:panel.mouseSpeed/100f;
                movePointer(dx*gain,dy*gain);
            }
            public void mouseButton(int b,boolean down) {
                if (down) input.restoreFingerCursor();
                if (!padInput(2,b,down?1:0)) input.button(b,down);
            }
            public void mouseScroll(float v,float h) { content.scrollFine(-v,h,Input.WHEEL); }
            public void captureChanged(boolean has) { if(!has) { mouse.releaseMouse(); mouse.postDelayed(XdesxActivity.this::capture,200); } }
            public Object target() {
                XdesxWindow target=phoneInputTarget();
                return phoneTargets.current(target==null ? null : target.phoneTarget());
            }
            public boolean latched() { return false; }
            public android.widget.EditText macField() {
                return boundMacField!=null && boundMacField==focusedMacField() ? boundMacField : null;
            }
            public Object macFocus() {
                XdesxWindow target=phoneInputTarget();
                return target==null ? null : target.loginFocus();
            }
            public boolean phoneEditor() {
                XdesxWindow target=phoneInputTarget();
                return !gamePassthrough && (target==null || !target.androidEditor());
            }
            public boolean physicalKey(KeyEvent e) { return routePhoneKey(e); }
        });
        layout.addView(mouse,new android.widget.FrameLayout.LayoutParams(1,1));
        idleMinutes=getSharedPreferences("xdesx-phone",MODE_PRIVATE).getInt("idle-minutes",5);
        landscapeTrackpad=getSharedPreferences("xdesx-phone",MODE_PRIVATE).getBoolean("landscape-trackpad",false);
        leaveFullscreenOnChange=getSharedPreferences("xdesx-phone",MODE_PRIVATE).getBoolean("leave-fullscreen",false);
        widgets=new DesktopWidgets(this,layout);
        panel=new XdesxPanelState(this, () -> { if (linux != null) linux.regionSourceChanged(); }, this::keyboardEnvironmentChanged);
        pad.setNaturalScroll(panel.reverse);
        functionKeys=new PhoneFunctionKeys(this);
        functionKeys.attach(layout,pad,phoneViewport,this::functionKey,this::phoneText);
        recorder = new DesktopCapture(this, () -> { if (controls != null) controls.captureChanged(); });
        games = new GameControls(layout,input,() -> {
            if (controls != null) controls.gameControlsChanged();
            if (!games.active()) {
                boolean wide=getSharedPreferences("xdesx-phone",MODE_PRIVATE).getBoolean("locked-landscape",startsLandscape);
                setRequestedOrientation(wide ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE : ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
            }
            syncPhoneImeFocus(wantedRoute());
        }, () -> controls.quickCapture(), () -> phoneResumed && !switching && !isFinishing() && !isDestroyed()
                && manualIme==null && !controls.showing() && !controls.typing());
        controls=new XdesxPhoneControls(this,column,functionKeys,recorder,new XdesxPhoneControls.Actions() {
            public boolean canPlay(){return gamesAvailable();}
            public boolean playing(){return games.active();}
            public void gameControls(boolean custom){openGameControls(custom);}
            public void touchpad(){games.exit();}
            public void prepareCapture(){updateCaptureSource();}
            public boolean canSwitchRenderer(){
                return !switching && !carActive && !casting() && fullWindow == null &&
                        external > 0 && external == geometryDisplay && hasWindowLayers() &&
                        SurfaceProbe.canSwitch(phoneMode ? phoneScreen : DesktopInput.view());
            }
            public boolean canStartPhoneDesktop(){return external<0 && !phoneMode && displays!=null && output()==null;}
            public boolean usingPhoneDesktop(){return phoneMode && !carActive;}
            public void startPhoneDesktop(){
                if (phoneMode) {leavePhoneRequested=true; place();}
                else XdesxActivity.this.startPhoneDesktop();
            }
            public boolean landscapeTrackpad(){return landscapeTrackpad;}
            public void setLandscapeTrackpad(boolean enabled){
                landscapeTrackpad=enabled;
                getSharedPreferences("xdesx-phone",MODE_PRIVATE).edit().putBoolean("landscape-trackpad",enabled).apply();
                sizePhoneScreen();
            }
            public boolean leaveFullscreenOnChange(){return leaveFullscreenOnChange;}
            public void setLeaveFullscreenOnChange(boolean enabled){
                leaveFullscreenOnChange=enabled;
                getSharedPreferences("xdesx-phone",MODE_PRIVATE).edit().putBoolean("leave-fullscreen",enabled).apply();
            }
            public void rotatePhone(boolean landscape){
                lockPhoneOrientation(landscape);
            }
            public void keyboard(){togglePhoneKeyboardFromToolbar();}
            public void exitFullscreen(){ returnToWindow(); }
            public void toggleGame(){
                XdesxWindow w=phonePassthroughTarget();
                if(windowCapture!=null) stopWindowCapture();
                else if(w!=null) startWindowCapture(w);
                else if(fullWindow!=null && !switching) setGame(!gamePassthrough);
                else setLinuxGameCapture(!linuxGameCapture);
            }
            public Runnable quitTarget(){
                XdesxWindow target=fullWindow;
                return target==null || switching ? null : () -> {
                    if(fullWindow==target && !switching) target.stop();
                };
            }
            public String displaySummary(){
                Display d=displays.getDisplay(external);
                if(d==null || panel==null || xSize==null)return "";
                return d.getName()+" · "+xSize.replace("x"," × ");
            }
            public void bringBack(){
                if(panel!=null){ panel.bringBackSequence++; panel.publish(); }
            }
            public void recover(){panelAction("recover");}
            public boolean hasWindowLayers(){return runtime!=null && runtime.hasWindowLayers();}
            public boolean restoreDisplay(){return SurfaceProbe.useXRender();}
            public void permissions(){connectionPage();}
            public XdesxCast wireless(){return cast;}
            public boolean wirelessReady(){
                if(injector==null)setup();
                return injector!=null;
            }
            public void openWireless(Runnable open) {
                withLocalNetwork("wireless", open);
            }
            public boolean onCable(){return external>0 && TargetDisplay.isWired(displays.getDisplay(external));}
            public void endSession(){confirmEndDesktop();}
            public void menuDismissed(){armPhoneTimeout();games.refocus();}
            public void outputsChanged(){if(panel!=null)panel.outputsChanged();}
            public void typingChanged(){if(!isDestroyed())syncDesktopKeys();}
            public void idleMinutes(int value){
                idleMinutes=value;
                getSharedPreferences("xdesx-phone",MODE_PRIVATE).edit().putInt("idle-minutes",value).apply();
                refreshPhoneControls();
                armPhoneTimeout();
            }
        });
        refreshPhoneControls();
        blankScreen=new View(this);
        blankScreen.setBackgroundColor(android.graphics.Color.BLACK);
        blankScreen.setVisibility(View.GONE);
        layout.addView(blankScreen,new android.widget.FrameLayout.LayoutParams(-1,-1));
        layout.setOnApplyWindowInsetsListener((v,insets) -> {
            if (controls!=null) sizePhoneScreen();
            boolean visible=insets.isVisible(WindowInsets.Type.ime());
            if (manualIme!=null && visible) manualIme.visible();
            if (phoneImeVisible!=visible) {
                phoneImeVisible=visible;
                XdesxWindow editor=XdesxWindow.focused();
                if (visible && phoneImeFocus.lent() && editor!=null && editor.ownsAndroidEditor() && !editor.mac())
                    visibleIme.shown(editor.displayId());
                if (!visible && visibleIme.hidden()) restorePhoneIme();
                refreshPhoneControls();
                if(visible) wakePhone();
                armPhoneTimeout();
                syncDesktopKeys();
            }
            return v.onApplyWindowInsets(insets);
        });
        setContentView(layout);
        sizePhoneScreen();
        displays = getSystemService(DisplayManager.class);
        castCursor = new CastCursor(WirelessDisplay.get(this));
        input.cursorShown=() -> WirelessDisplay.get(this).pointerInPicture(true);
        WirelessDisplay.get(this).setWebInput(router.device(Router.REMOTE), () -> {
            if (casting()) returnToWindow();
        });
        cast=new XdesxCast(this,id->{
            if (isDestroyed() || isFinishing() || id != WirelessDisplay.displayId()) return;
            castDisplay=id;
            place();
            settingsHandler.removeCallbacks(followCastCursor);
            settingsHandler.post(followCastCursor);
        },() -> controls.wirelessChanged(),() -> {if(!isDestroyed())syncDesktopKeys();});
        XdesxApp desktopApp=(XdesxApp)getApplication();
        resumePhoneAfterDenial=!desktopApp.deniedDesktopOutputs.isEmpty();
        desktopApp.desktopController=this;
        displays.registerDisplayListener(this,null);
        devices=getSystemService(InputManager.class);
        devices.registerInputDeviceListener(this,settingsHandler);
        for (int id:devices.getInputDeviceIds()) {
            refreshPhysicalPointer(id);
            if(externalKeyboard(id)) keyboards.add(id);
        }
        keyboardEnvironmentChanged();
        AppSession session=AppSession.get(this);
        session.addSourceObserver(activationChanged);
        session.activateIfPaired();
        shizukuArrivalDeadline=SystemClock.uptimeMillis()+10000;
        settingsHandler.post(activationChanged);
        try {macProfiles=new XdesxMacProfiles(this);} catch(IOException e){error(e.toString());}
        place();
        try { linux = new XdesxLinux(this, this::error, retry -> runOnUiThread(()->{
            if(!isFinishing() && !isDestroyed()) new android.app.AlertDialog.Builder(this)
                .setMessage(com.termux.x11.app.R.string.xu_restart_size_linux)
                .setNegativeButton(android.R.string.cancel,null)
                .setPositiveButton(com.termux.x11.app.R.string.xu_restart_size_confirm,(d,b)->retry.run()).show();
        }), // A Linux program wants the microphone (LinuxMic) or streams a camera (LinuxCamera)
            () -> runOnUiThread(() -> runtimePermissions.request(REQUEST_MICROPHONE, android.Manifest.permission.RECORD_AUDIO)),
            () -> runOnUiThread(() -> runtimePermissions.request(REQUEST_CAMERA, android.Manifest.permission.CAMERA))); }
        catch (IOException e) { error(e.toString()); }
        notifications=new XdesxNotifications(this);
        notifications.setOpener(this::openNotification);
        AppUpdate.get(this).setListener(updateChanged);
        AppUpdate.get(this).checkIfDue();
        // "End xdesx" on the notification of a web display or an app that outlived this screen: nothing to ask about
        if (endRequested()) endDesktop(); else openDesktop();
        if (openAiRequest()) offerStartupSetup = false;
    }
    /**
     * The desktop: the app's own, at :19 - there is one owner of it in the process and this asks it to start (XdesxRuntime).
     * Opened from onCreate, and again when the app is opened from the launcher: while the desktop is starting or running
     * the call is a no-op that hands the owner this controller's callbacks - a desktop that ended (its session or its X
     * server died, docs/LIFECYCLE.md) is never restarted by itself, so the user opening the app is the only start there is.
     */
    private void openDesktop() {
        runtime=XdesxRuntime.get(this,this::error);
        // The 60 Hz pacing target was calibrated on a 120 Hz primary display.
        Display display=getDisplay();
        float hz=display==null ? 0 : LorieView.fastestRate(display);
        boolean primary=display!=null && display.getDisplayId()==Display.DEFAULT_DISPLAY &&
                external<=0 && hz>=119 && hz<=121;
        runtime.start(primary,notifications,widgets,
            (key,app) -> runOnUiThread(() -> openWindow(key,app,SystemClock.elapsedRealtime()+25000)),
            (key,component,reply) -> runOnUiThread(() -> prepareResizedApp(key,component,reply)));
        widgets.requestConnection();
    }
    @Override protected void onNewIntent(android.content.Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        if (openAiRequest()) return;
        if (endRequested()) confirmEndDesktop(); else openDesktop();
    }
    private boolean openAiRequest() {
        android.content.Intent intent = getIntent();
        if (OpenPlatform.OPEN.equals(intent.getAction())) {
            intent.setAction(null);
            OpenPlatform.get(this).openWaiting(this);
        }
        if (!OpenPlatform.SHOW.equals(intent.getAction())) return false;
        intent.setAction(null);
        if (getDisplay() == null || getDisplay().getDisplayId() != 0)
            return false;
        controls.showPlatform();
        return true;
    }
    /** The notification's action, once: the recents hand the same intent out again. */
    private boolean endRequested() {
        android.content.Intent intent=getIntent();
        boolean end=intent.getBooleanExtra(DesktopService.EXTRA_END,false) &&
                (intent.getFlags()&android.content.Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY)==0;
        intent.removeExtra(DesktopService.EXTRA_END);
        return end;
    }
    private void movePointer(float dx,float dy) {
        input.restoreFingerCursor();
        if (!padInput(1,dx,dy)) moveXPointer(dx,dy);
    }
    private void moveXPointer(float dx,float dy) {
        restX+=dx; restY+=dy;
        int x=(int)restX,y=(int)restY;
        restX-=x; restY-=y;
        if(x!=0 || y!=0) input.move(x,y);
    }
    private void capture() {
        if(mouse!=null && fullWindow == null && !switching && external>=0 && !isDestroyed() && hasWindowFocus()) {
            mouse.requestFocus();
            if (hideImeOnReturn) {
                hideImeOnReturn = false;
                getWindow().getInsetsController().hide(WindowInsets.Type.ime());
            }
            if(!desktopNative && !mouse.hasPointerCapture()) mouse.requestPointerCapture();
        }
    }
    @Override public void onTopResumedActivityChanged(boolean top) {
        super.onTopResumedActivityChanged(top);
        if (Build.VERSION.SDK_INT >= 37 && phoneImeFocus.topChanged(top) && phoneResumed)
            syncPhoneImeFocus(wantedRoute());
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        // The viewer passing through this display on unplug takes the focus for a moment, and the system then shows
        // its bars over the desktop: hide them again, as onCreate does, whenever the focus comes back
        if(focused) getWindow().getDecorView().setSystemUiVisibility(5894);
        syncDesktopKeys(); // a dialog of this window opened or closed (XdesxCast.typing)
        if (focused) {
            if (manualIme!=null) {
                manualIme.focused();
                return;
            }
            capture();
            syncMacKeyboard();
            if (macKeyboardPending) postMacKeyboard();
        } else {
            leavingGameTouch=false;
            releasePhoneKeys(-1);
            // A focus handoff can occur mid-drag. Touch still gets UP/CANCEL
            // and onPause releases all devices if the controller goes away.
            if (!phoneImeFocus.lent()) {
                if (games!=null) games.release();
                if (pad!=null) pad.cancel();
                padCycle.finish(true);
                router.cancelAll();
            }
            if (mouse!=null) mouse.releaseMouse();
        }
        // Android lets only the focused window read the clipboard, and on the phone that is this one, not the
        // LorieView's: a copy made in another app is told to the desktop when the desktop comes back
        if(focused) { LorieView v=DesktopInput.view(); if(v!=null) v.checkForClipboardChange(); }
    }
    private ActivationPage activation;
    private ActivationPage.Recovery recovery;
    private final Runnable updateChanged=() -> { controls.updateChanged(); offerUpdate(); };
    /** Not over the activation page, and not while the phone shows something else: the next chance is as good. */
    private void offerUpdate() {
        AppUpdate update=AppUpdate.get(this);
        if (phoneResumed && activation==null && recovery==null && update.toAnnounce() && controls.offerUpdate()) update.announced();
    }
    private final PairingNotifications pairingNotifications = new PairingNotifications();
    private static final String PAIRING_PERMISSION_OFFERED = "pairing-notification-offered";
    private boolean offerStartupSetup=true;
    private long shizukuArrivalDeadline;
    private final Runnable activationChanged=this::refreshActivation;
    private void refreshActivation() {
        settingsHandler.removeCallbacks(activationChanged);
        if (isFinishing() || isDestroyed() || connection!=null) return;
        AppSession session=AppSession.get(this);
        if (session.injectorReady()) {
            offerStartupSetup=false;
            dismissRecovery();
            if (activation!=null) {
                activation.close();
                activation=null;
                settingsHandler.removeCallbacks(checkSetup);
            }
            openInjector();
            return;
        }
        ShellActivation shell=session.shell();
        if (recovery != null) {
            // The Shizuku binder can arrive or disappear while the sheet is open.
            recovery.showShizuku(session.shizukuState() == AppSession.SHIZUKU_NO_PERMISSION);
            return;
        }
        if (!offerStartupSetup || shell.isStarting() || shell.isPairing()) return;
        if (shell.discoveryBlocked() && !offeredDiscoveryPermission && !ShellActivation.networkAllowed(this)) {
            if (!phoneResumed) return;
            offeredDiscoveryPermission = true;
            offerStartupSetup = false;
            withLocalNetwork("discovery", () -> {
                offerStartupSetup = true;
                session.activateIfPaired();
            });
            return;
        }
        // Shizuku publishes its binder asynchronously. If it never arrives, first-time
        // users still need a way to pair. Shell recovery reports its own terminal state.
        boolean binderPending=session.shizukuArriving();
        if (binderPending && SystemClock.uptimeMillis()<shizukuArrivalDeadline) {
            settingsHandler.postAtTime(activationChanged,shizukuArrivalDeadline);
            return;
        }
        ActivationProblem problem = shell.problem();
        if (problem != null && problem.noPort && !phoneResumed) return;
        offerStartupSetup=false;
        if (binderPending && session.previouslyUsedShizuku() && !shell.hasKey()) {
            error(getString(com.termux.x11.app.R.string.xu_start_shizuku_then_return_to_xdesx));
        } else if (!shell.hasKey() || shell.pairingLost()) setup();
        else if (problem != null && problem.noPort) {
            recovery = new ActivationPage.Recovery(this, session.shizukuState() == AppSession.SHIZUKU_NO_PERMISSION,
                    () -> useShizuku(session), () -> {
                        dismissRecovery();
                        offerStartupSetup = true;
                        session.activateIfPaired();
                        refreshActivation();
                    });
            ActivationPage.Recovery shown = recovery;
            shown.dialog.setOnDismissListener(d -> { if (recovery == shown) recovery = null; });
        } else if (problem != null) error(ShellText.localize(this, problem.message));
    }

    private void dismissRecovery() {
        if (recovery == null) return;
        recovery.dialog.dismiss();
        recovery = null;
    }

    private void useShizuku(AppSession session) {
        if (session.injectorReady()) {
            refreshActivation();
            return;
        }
        if (session.shizukuState() == AppSession.SHIZUKU_NO_PERMISSION) {
            if (session.permissionDeniedForGood()) {
                error(getString(com.termux.x11.app.R.string.xd_act_shizuku_settings));
                return;
            }
            try {
                session.requestPermission();
                return;
            } catch (RuntimeException e) {
                Log.w("Xdesx", "Shizuku permission request failed", e);
            }
        }
        error(getString(com.termux.x11.app.R.string.xu_start_shizuku_then_return_to_xdesx));
    }

    private final Runnable checkSetup=new Runnable() {
        public void run() {
            if(activation==null || isDestroyed() || isFinishing()) return;
            if(AppSession.get(XdesxActivity.this).injectorReady()) {
                activation.close();activation=null;openInjector();return;
            }
            activation.refresh();
            settingsHandler.postDelayed(this,1000);
        }
    };
    private void setup() {
        AppSession session=AppSession.get(this);
        if(openAuthorizedIfReady(session)) return;
        ShellActivation shell=session.shell();
        // With a key that adbd has not refused, a missing server is a start, not a pairing: the page's steps would ask for
        // a pairing the key already has. refreshActivation reports the outcome of that start.
        if (shell.hasKey() && !shell.pairingLost()) {
            Runnable retry = () -> { offerStartupSetup = true; shell.retry(); };
            if (shell.discoveryBlocked()) withLocalNetwork("discovery", retry);
            else retry.run();
            return;
        }
        pairingPage(session);
    }
    /** The panel's connection item: the page itself, without a start first. Whoever gets there may want to pair again. */
    private void connectionPage() {
        AppSession session=AppSession.get(this);
        if(!openAuthorizedIfReady(session)) pairingPage(session);
    }
    /** True when there is nothing to pair: the injector is there, so the page would only repeat that. */
    private boolean openAuthorizedIfReady(AppSession session) {
        if(!session.injectorReady()) return false;
        offerStartupSetup=false;
        openInjector();
        error(getString(com.termux.x11.app.R.string.xu_desktop_controls_are_authorized));
        return true;
    }
    private void pairingPage(AppSession session) {
        if(activation!=null) return;
        ShellActivation shell=session.shell();
        offerStartupSetup=false;
        activation=new ActivationPage(this,new SettingsUi(this),shell,session.shizukuInstalled(),new ActivationPage.Actions(){
            public void withPairingNetwork(Runnable action) {
                withLocalNetwork("manual-pair", action);
            }
            public void openPairingSettings(){
                ActivationPage requested = activation;
                withLocalNetwork("pair", () -> {
                    if (requested == null || activation != requested) return;
                    pairingNotifications.open();
                    advancePairing();
                });
            }
            public void useShizuku(){
                XdesxActivity.this.useShizuku(session);
            }
            public void cancelled(){activation=null;settingsHandler.removeCallbacks(checkSetup);}
        });
        // Don't prompt on ordinary starts, reconnects or while Shizuku is an option.
        pairingNotifications.showPage(!shell.hasKey() && !session.shizukuInstalled()
                && !getSharedPreferences("xdesx-phone", MODE_PRIVATE).getBoolean(PAIRING_PERMISSION_OFFERED, false));
        settingsHandler.post(checkSetup);
        settingsHandler.post(this::advancePairing);
    }
    private static final int REQUEST_LOCAL_NETWORK = 736;
    private boolean offeredDiscoveryPermission;

    private void withLocalNetwork(String operation, Runnable action) {
        if (isFinishing() || isDestroyed()) return;
        if (android.os.Build.VERSION.SDK_INT < 37 || ShellActivation.networkAllowed(this)) {
            action.run();
            return;
        }
        runtimePermissions.network(operation, action, REQUEST_LOCAL_NETWORK,
                android.Manifest.permission.ACCESS_LOCAL_NETWORK);
    }

    private static final int REQUEST_WIFI_NAME = 733;
    private static final int REQUEST_PAIRING_NOTIFICATIONS = 731;
    private static final int REQUEST_PAIRING_SETTINGS = 732;
    private static final int REQUEST_MICROPHONE = 734;
    /** Said once per process: Linux programs hear silence without the microphone permission. */
    private static boolean toldMicDenied;
    private static final int REQUEST_CAMERA = 735;
    /** Said once per process: Linux programs get no picture without the camera permission. */
    private static boolean toldCameraDenied;
    private final RuntimePermissions runtimePermissions = new RuntimePermissions((permissions, request) -> {
        if (!isFinishing() && !isDestroyed()) requestPermissions(permissions, request);
    });

    private boolean pairingPageActive() {
        return phoneResumed && !isFinishing() && !isDestroyed() && activation != null && activation.isShowing()
                && !AppSession.get(this).injectorReady();
    }

    private void advancePairing() {
        if (!pairingNotifications.needsCheck() || runtimePermissions.busy() || !pairingPageActive()) return;
        android.app.NotificationManager manager = getSystemService(android.app.NotificationManager.class);
        PairingService.ensureChannel(this);
        android.app.NotificationChannel channel = manager.getNotificationChannel(PairingService.CHANNEL);
        boolean granted = Build.VERSION.SDK_INT < 33 || checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)
                == android.content.pm.PackageManager.PERMISSION_GRANTED;
        PairingNotifications.Action action = pairingNotifications.next(granted, manager.areNotificationsEnabled(),
                channel != null && channel.getImportance() != android.app.NotificationManager.IMPORTANCE_NONE);
        switch (action) {
            case REQUEST:
                getSharedPreferences("xdesx-phone", MODE_PRIVATE).edit().putBoolean(PAIRING_PERMISSION_OFFERED, true).apply();
                try {
                    if (Build.VERSION.SDK_INT >= 33)
                        runtimePermissions.request(REQUEST_PAIRING_NOTIFICATIONS, android.Manifest.permission.POST_NOTIFICATIONS);
                } catch (RuntimeException e) {
                    Log.w("Xdesx", "pairing notification permission", e);
                    pairingNotifications.permissionAnswered();
                    runtimePermissions.answered(REQUEST_PAIRING_NOTIFICATIONS);
                    settingsHandler.post(this::advancePairing);
                }
                break;
            case ENABLE_APP:
            case ENABLE_CHANNEL:
                showPairingNotificationHelp(action);
                break;
            case START:
                openWirelessSettingsForPairing(true);
                break;
            case NONE:
                break;
        }
    }

    @Override public void onRequestPermissionsResult(int request, String[] permissions, int[] grants) {
        super.onRequestPermissionsResult(request, permissions, grants);
        if (request == REQUEST_WIFI_NAME && panel != null) panel.publish();
        // Even an empty result ends the request. Re-read all three switches when the activity is resumed.
        if (request == REQUEST_PAIRING_NOTIFICATIONS) pairingNotifications.permissionAnswered();
        if (request == REQUEST_MICROPHONE && grants.length > 0) {
            if (grants[0] == android.content.pm.PackageManager.PERMISSION_GRANTED) {
                LinuxService.appsPermissionGranted(this);  // first: capturing in the background needs its type
            } else if (!toldMicDenied) {
                toldMicDenied = true;
                error(getString(com.termux.x11.app.R.string.xu_linux_mic_denied));
            }
            if (linux != null) linux.microphoneAnswered();
        }
        if (request == REQUEST_CAMERA && grants.length > 0) {
            if (grants[0] == android.content.pm.PackageManager.PERMISSION_GRANTED) {
                LinuxService.appsPermissionGranted(this);  // first: the camera in the background needs its type
            } else if (!toldCameraDenied) {
                toldCameraDenied = true;
                error(getString(com.termux.x11.app.R.string.xu_linux_camera_denied));
            }
            if (linux != null) linux.cameraAnswered();
        }
        runtimePermissions.answered(request);
        if (request == REQUEST_LOCAL_NETWORK) {
            boolean granted = !isFinishing() && !isDestroyed() && ShellActivation.networkAllowed(this);
            runtimePermissions.networkResult(granted);
            if (!granted && !isFinishing() && !isDestroyed())
                error(getString(com.termux.x11.app.R.string.xu_local_network_required));
        }
        if (pairingNotifications.needsCheck()) settingsHandler.post(this::advancePairing);
    }

    private void showPairingNotificationHelp(PairingNotifications.Action action) {
        boolean channel = action == PairingNotifications.Action.ENABLE_CHANNEL;
        Intent settings = new Intent(channel ? android.provider.Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS
                : android.provider.Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                .putExtra(android.provider.Settings.EXTRA_APP_PACKAGE, getPackageName());
        if (channel) settings.putExtra(android.provider.Settings.EXTRA_CHANNEL_ID, PairingService.CHANNEL);
        ActivationPage page = activation;
        page.showNotificationHelp(() -> {
            if (activation != page || !pairingPageActive()) return;
            try {
                startActivityForResult(settings, REQUEST_PAIRING_SETTINGS);
                pairingNotifications.visitingSettings(action);
            } catch (RuntimeException e) {
                error(getString(com.termux.x11.app.R.string.xu_wireless_pairing_failed) + e.getLocalizedMessage());
            }
        }, () -> {
            if (activation == page && pairingPageActive()) openWirelessSettingsForPairing(false);
        });
    }

    private void openWirelessSettingsForPairing(boolean withNotification) {
        try {
            if (withNotification) startForegroundService(PairingService.startIntent(this));
            startActivity(new Intent(android.provider.Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS)
                    .putExtra(":settings:fragment_args_key", "toggle_adb_wireless"));
        } catch (RuntimeException e) {
            error(getString(com.termux.x11.app.R.string.xu_wireless_pairing_failed) + e.getLocalizedMessage());
        }
    }

    private void openInjector() {
        if (connection!=null) return;
        DesktopConnection pending=new DesktopConnection();
        connection=pending;
        pending.viaShizuku=AppSession.get(this).openDesktopController(pending);
        if (pending.viaShizuku==null) connection=null;
    }
    private boolean resumePhoneAfterDenial;
    private final WiredViewerRetry wiredRetry=new WiredViewerRetry();
    private int awaitingViewer=Display.INVALID_DISPLAY;
    private long viewerDeadline;
    private final Runnable checkWiredViewer=this::place;

    private void clearViewerWait() {
        awaitingViewer=Display.INVALID_DISPLAY;
        wiredRetry.clearMove();
        settingsHandler.removeCallbacks(checkWiredViewer);
    }

    private void rejectOutput(Display display, String reason) {
        clearViewerWait();
        int id=display.getDisplayId();
        if (displays.getDisplay(id)!=null && ((XdesxApp)getApplication()).deniedDesktopOutputs.add(id)) {
            resumePhoneAfterDenial=!phoneMode && external<0;
            Log.w("Xdesx","Desktop handoff to "+id+" failed: "+reason);
            // A SecurityException: the system will not host app windows there (mirroring, or a display that cannot
            // host tasks). Say what to change, once per connection.
            if (((XdesxApp)getApplication()).toldDesktopOutputs.add(id))
                Toast.makeText(this,reason.contains("SecurityException") ? com.termux.x11.app.R.string.xu_output_mirror_only
                        : com.termux.x11.app.R.string.xu_output_handoff_failed,Toast.LENGTH_LONG).show();
        }
        settingsHandler.post(checkWiredViewer);
    }

    private void launchViewer(int display) {
        ActivityOptions opts=ActivityOptions.makeBasic();
        opts.setLaunchDisplayId(display);
        int flags=Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_NO_ANIMATION;
        // An APK replacement can leave the singleInstance viewer task on display 0 after its
        // virtual display is gone. Reusing that record can attach the SurfaceView there before
        // the move and leave the renderer without a target. Only recreate a cold phone viewer:
        // a live viewer (including one in transit from HDMI) must keep its session.
        if (phoneMode && display==phoneDisplay && MainActivity.getInstance("")==null)
            flags|=Intent.FLAG_ACTIVITY_CLEAR_TASK;
        startActivity(new Intent(this,MainActivity.class).putExtra("xdesx_quiet",true)
                .addFlags(flags),opts.toBundle());
    }

    private static MainActivity liveViewer() {
        MainActivity host=MainActivity.getInstance("");
        return host!=null && !host.isFinishing() && !host.isDestroyed() &&
                host.getIntent().getBooleanExtra("xdesx_quiet",false) && host.getDisplay()!=null ? host : null;
    }

    /** Move only our existing viewer. An accepted cold launch still needs to reach
     * the requested display before its input route or the phone surface is changed. */
    private boolean acceptWiredViewer(Display target) {
        int id=target.getDisplayId();
        MainActivity host=liveViewer();
        boolean live=host!=null;
        // An external display can reappear while the viewer still has a route but its
        // Activity has finished. A direct launch there may be forbidden. Recreate only
        // the missing phone viewer, then wait for its attachment before moving it.
        if (!live && phoneMode && !carActive && !leavePhoneRequested && injector!=null &&
                phoneDisplay>0 && displays.getDisplay(phoneDisplay)!=null &&
                wiredRetry.restoreMissing(id,TargetDisplay.isWired(target),phoneDisplay,external)) {
            clearViewerWait();
            returnedViewerTask=-1;
            try {
                launchViewer(phoneDisplay);
                settingsHandler.post(checkWiredViewer);
            } catch (RuntimeException error) {
                wiredRetry.cancel();
                rejectOutput(target,"could not restore phone viewer: "+error);
            }
            return false;
        }
        if (live && wiredRetry.accepts(host.getTaskId(),host.getDisplay().getDisplayId(),id,
                host.getWindow().getDecorView().isAttachedToWindow())) {
            clearViewerWait();
            return true;
        }
        if (awaitingViewer!=id) {
            if (live && external>0 && injector==null) return false;
            awaitingViewer=id;
            viewerDeadline=SystemClock.uptimeMillis()+5000;
            int from=live ? host.getDisplay().getDisplayId() : -1;
            try {
                if (from>0 && (from==external || from==phoneDisplay)) {
                    if ((from==phoneDisplay && phoneMode || from==castDisplay) && TargetDisplay.isWired(target)) {
                        // A display callback can arrive after the binder call returns.
                        // Don't mark the destination as denied while this viewer is moving.
                        int task=host.getTaskId();
                        wiredRetry.moving(task);
                        boolean acknowledged=false;
                        try {
                            acknowledged=injector.movePhoneDesktop(from,id,task);
                        } catch (RemoteException | RuntimeException error) {
                            Log.w("Xdesx","Checking wired viewer after task move error",error);
                        }
                        if (!acknowledged) viewerDeadline=SystemClock.uptimeMillis()+500;
                    } else if (!injector.movePhoneDesktop(from,id,host.getTaskId())) {
                        rejectOutput(target,"task move declined");
                        return false;
                    }
                } else try {
                    launchViewer(id);
                } catch (SecurityException e) {
                    // Some wired outputs reject a direct cold launch, yet accept the same
                    // move as a hot plug. Never do this for a cast, car or virtual display.
                    if (wiredRetry.denied(id,TargetDisplay.isWired(target),
                            !live && external<0 && !phoneMode && phoneDisplay<0)) {
                        clearViewerWait();
                        Log.i("Xdesx","Cold wired launch denied, preparing phone viewer for "+id);
                        settingsHandler.post(checkWiredViewer);
                        return false;
                    }
                    if (!live || injector==null || !injector.movePhoneDesktop(from,id,host.getTaskId())) throw e;
                }
            } catch (RemoteException | RuntimeException e) {
                rejectOutput(target,e.toString());
                return false;
            }
        }
        if (SystemClock.uptimeMillis()>=viewerDeadline) rejectOutput(target,"viewer did not attach");
        else {
            settingsHandler.removeCallbacks(checkWiredViewer);
            settingsHandler.postDelayed(checkWiredViewer,100);
        }
        return false;
    }

    /** A display that refused the desktop changed state: try it again. */
    void retryOutput() { if (!isFinishing() && !isDestroyed()) place(); }
    private void place() {
        if (isFinishing() || isDestroyed()) return;
        Display wired=output();
        XdesxApp app=(XdesxApp)getApplication();
        if (awaitingViewer>=0 && (wired==null || wired.getDisplayId()!=awaitingViewer)) clearViewerWait();
        if (wiredRetry.pending()) {
            int selected=TargetDisplay.isWired(wired) && !leavePhoneRequested && !carActive &&
                    !switching && fullWindow==null ? wired.getDisplayId() : Display.INVALID_DISPLAY;
            MainActivity host=liveViewer();
            boolean attached=phoneDisplay>0 && external==phoneDisplay && host!=null && host.getTaskId()>=0 &&
                    host.getDisplay().getDisplayId()==phoneDisplay && host.getWindow().getDecorView().isAttachedToWindow();
            switch (wiredRetry.next(selected,injector!=null,phoneMode,attached,SystemClock.uptimeMillis())) {
                case WAIT_SERVICE: return;  // DesktopConnection will call place().
                case START_PHONE:
                    settingsHandler.postDelayed(checkWiredViewer,WiredViewerRetry.TIMEOUT_MS);
                    showPhoneDesktop();
                    return;
                case USE_PHONE:
                    // Let the usual phone path create and attach MainActivity before
                    // acceptWiredViewer moves its own task. No change to output() or the profile.
                    wired=null;
                    settingsHandler.removeCallbacks(checkWiredViewer);
                    settingsHandler.postDelayed(checkWiredViewer,100);
                    break;
                case MOVE:
                    settingsHandler.removeCallbacks(checkWiredViewer);
                    Log.i("Xdesx","Moving prepared viewer from "+phoneDisplay+" to "+selected);
                    break;
                case FAILED:
                    rejectOutput(wired,"phone viewer did not attach");
                    return;
                case CANCEL:
                    settingsHandler.removeCallbacks(checkWiredViewer);
                    if (wired==null && !phoneMode && external<0) resumePhoneAfterDenial=true;
                    break;
            }
        }
        if (wired==null && resumePhoneAfterDenial && external<0 && !phoneMode && injector!=null) {
            resumePhoneAfterDenial=false;
            startPhoneDesktop();
            return;
        }
        boolean physical=wired!=null && TargetDisplay.isReal(wired) && wired.getDisplayId()!=WirelessDisplay.displayId();
        if (physical && external!=wired.getDisplayId()) {
            if (switching) return;
            if (fullWindow!=null) {toggleWindow(fullWindow);return;}
            if (!acceptWiredViewer(wired)) return;
            desktopNative=false;
        }
        if ((phoneMode || phoneDisplay>=0) && (wired!=null || leavePhoneRequested)) {
            if (switching) return;
            if (fullWindow!=null) {toggleWindow(fullWindow);return;}
            if (phoneDisplay>=0 && wired!=null && !physical) {
                MainActivity host=MainActivity.getInstance("");
                if (injector==null) return;
                try {
                    if (host!=null && !host.isFinishing() && !host.isDestroyed() && host.getDisplay()!=null &&
                            host.getDisplay().getDisplayId()==phoneDisplay && !injector.movePhoneDesktop(phoneDisplay,wired.getDisplayId(),host.getTaskId())) return;
                } catch(RemoteException e){error(e.toString());return;}
            }
            hidePhoneDesktop(wired!=null);
        }
        Display d=phoneMode ? displays.getDisplay(phoneDisplay) : wired;
        if (d==null || external==d.getDisplayId()) return;
        if(!physical && external>0 && external!=d.getDisplayId()){
            if(switching)return;
            if(fullWindow!=null){toggleWindow(fullWindow);return;}
            MainActivity host=MainActivity.getInstance("");
            if(host!=null && injector!=null)try{
                if(!injector.movePhoneDesktop(external,d.getDisplayId(),host.getTaskId()))return;
            }catch(RemoteException e){error(e.toString());return;}
            desktopNative=false;
        }
        if (phoneMode && injector!=null) {
            MainActivity host=MainActivity.getInstance("");
            if (host!=null && !host.isFinishing() && !host.isDestroyed() && host.getDisplay()!=null
                    && host.getDisplay().getDisplayId()==Display.DEFAULT_DISPLAY) try {
                if (injector.movePhoneDesktop(Display.DEFAULT_DISPLAY,d.getDisplayId(),host.getTaskId()))
                    returnedViewerTask=host.getTaskId();
            } catch(RemoteException e){Log.w("Xdesx","reattach desktop host",e);}
        }
        resumePhoneAfterDenial=false;
        cancelDesktopGestures();
        if (external!=d.getDisplayId()) {
            games.exit();
            recorder.source(-1,null);
        }
        external=d.getDisplayId();
        app.activeDesktopDisplay=external;
        if(external==WirelessDisplay.displayId())castDisplay=external;
        // Only now: a cable that refuses the desktop leaves it on the wireless display
        else if(TargetDisplay.isWired(d))cast.yieldToCable();
        armPhoneTimeout();
        routeDesktop();
        syncDesktopKeys(); // the viewer may have moved there before external said so
        MainActivity.returnDesktopViewer=returnViewer;
        MainActivity.displayAllowed=id -> id==WirelessDisplay.displayId() || id==app.phoneDesktopId || (!app.deniedDesktopOutputs.contains(id) && TargetDisplay.allowsDesktop(app,id));
        settingsHandler.removeCallbacks(revertRotation);
        attachRotation();
        applyDisplay();
        Prefs prefs=((LorieApp)getApplication()).getPrefs(createDisplayContext(d));
        prefs.pointerCapture.put(false);
        prefs.showAdditionalKbd.put(false);
        prefs.additionalKbdVisible.put(false);
        MainActivity currentHost=MainActivity.getInstance("");
        boolean reused=phoneMode && returnedViewerTask>=0 && currentHost!=null &&
                currentHost.getTaskId()==returnedViewerTask && !currentHost.isFinishing() && !currentHost.isDestroyed();
        if (!physical && !reused) launchViewer(external);
        mouse.postDelayed(() -> {
            if(isDestroyed() || isFinishing() || external!=d.getDisplayId()) return;
            if (!returningFromHdmi && (!phoneResumed || (!phoneImeFocus.lent() && !hasWindowFocus()))) showPhoneController();
            capture();
        },400);
    }
    private void showPhoneController() {
        ActivityOptions phone=ActivityOptions.makeCustomAnimation(this,0,0);
        phone.setLaunchDisplayId(Display.DEFAULT_DISPLAY);
        startActivity(new Intent(this,XdesxActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                |Intent.FLAG_ACTIVITY_REORDER_TO_FRONT|Intent.FLAG_ACTIVITY_NO_ANIMATION),phone.toBundle());
    }
    private void hidePhoneDesktop(boolean moved) {
        settingsHandler.removeCallbacks(verifyPhoneSurface);
        settingsHandler.removeCallbacks(recoverHiddenController);
        returningFromHdmi=false;
        returnedViewerTask=-1;
        leavePhoneRequested=false;
        setCarViewport(null);
        phoneViewport.reset();
        releasePhoneKeys(-1);
        if (screenPressed) { input.button(1,false); screenPressed=false; }
        mouse.releaseMouse();
        mouse.releasePointerCapture();
        getWindow().getInsetsController().hide(WindowInsets.Type.ime());
        carActive=false;
        AudioRoute.get(this).setCar(false);
        phoneMode=false;
        phoneViewport.setVisibility(View.GONE);
        updateDesktopRefresh();
        sizePhoneScreen();
        games.exit();
        recorder.source(-1,null);
        panel.outputDetached();
        external=-1;
        ((XdesxApp)getApplication()).activeDesktopDisplay=Display.INVALID_DISPLAY;
        desktopNative=false;
        syncDesktopKeys();
        MainActivity.xdesxHardwareCursor(false);
        try {
            if (injector!=null) injector.routeXdesxdesxtop(-1);
            if (moved && phoneDisplay>=0 && injector!=null) {
                int old=phoneDisplay;
                phoneDisplay=-1;
                ((XdesxApp)getApplication()).phoneDesktopId=-1;
                injector.releaseXdesxDisplay(old);
            }
        } catch(RemoteException e){error(e.toString());}
        armPhoneTimeout();
    }
    private int geometryDisplay=-1, geometryWidth, geometryHeight, geometryRotation;
    /** What the X screen was last given ("WxH" and DPI): kept while an X window is fullscreen. */
    private String xSize;
    private int xDpi;
    private boolean leaveFullscreenOnChange, leavingFullscreen;
    private android.graphics.Point outputSize(Display d) {
        android.graphics.Point px=new android.graphics.Point();
        d.getRealSize(px);
        // VirtualDisplay.resize posts a display notification asynchronously. Its old dimensions
        // can still be visible here, especially on rotation. The surface is already laid out.
        XdesxApp app=(XdesxApp)getApplication();
        if (carActive && app.carWidth>0) px.set(app.carWidth,app.carHeight);
        else if (phoneMode && phoneScreen.getWidth()>0 && phoneScreen.getHeight()>0)
            px.set(phoneScreen.getWidth(),phoneScreen.getHeight());
        return px;
    }
    private void updateFullscreenGeometry(android.graphics.Point px,boolean rotated) {
        if (switching || fullWindow==null || injector==null) return;
        castWidth = px.x;
        castHeight = px.y;
        try { injector.resizeXdesxFullscreen(fullWindow.displayId(),external,px.x,px.y,rotated); }
        catch(RemoteException e){Log.w("Xdesx","resize fullscreen input",e);}
    }
    /** Whose render % and UI size apply on d: an external screen's own, or the phone's in its current orientation
     *  (sizePhoneScreen's), or the car's. */
    private String screenKey(Display d) {
        if (!AppDisplay.PHONE_DESKTOP.equals(d.getName())) return ScreenProfiles.wiredKey(d);
        if (carActive) return XdesxPanelState.CAR;
        android.graphics.Rect bounds=getWindowManager().getCurrentWindowMetrics().getBounds();
        return bounds.width()>bounds.height() ? XdesxPanelState.PHONE_LANDSCAPE : XdesxPanelState.PHONE_PORTRAIT;
    }
    int uiScale() { return panel==null ? 100 : panel.scale; }
    boolean directMacFullscreen(int display) {
        return !switching && display == external && fullWindow != null && !fullWindow.androidEditor();
    }

    int uiRender() { return panel==null ? 100 : panel.render; }
    // xHold includes fullscreen X games in the background. Android fullscreen releases the phone surface.
    int phoneDesktopRender() {
        return phoneDesktopActive() && !carActive && fullWindow==null && !xHold && panel!=null ? panel.render : 0;
    }
    /** True if displayId is an X window's own display and that window is not fullscreen: what is drawn there is in X
     *  pixels. A Mac taken fullscreen is moved to another display, so asking "is it the fullscreen one" missed it. */
    boolean xWindowDisplay(int displayId) {
        for (XdesxWindow w:windows.values())
            if (w.displayId()==displayId) return w!=fullWindow && !w.fullscreen();
        return false;
    }
    /** The frame rate limit of the screen the desktop is on: the X server paces vsynced clients to it, and the
     *  phone's panel is asked for it instead of its fastest rate (an external screen's vote is LorieView's own). */
    private void capDesktop() {
        LorieView.capFramerate(external, panel.fps);
        if (phoneScreen != null) LorieView.preferDesktopRate(phoneScreen.getHolder().getSurface(), getDisplay(), phoneDisplay);
    }
    private void applyDisplay() { applyDisplay(false); }
    private void applyDisplay(boolean onlyGeometryChanges) {
        Display d=displays.getDisplay(external);
        if (d==null) return;
        android.graphics.Point px=outputSize(d);
        if(px.x<=0 || px.y<=0)return;
        int rotation=d.getRotation();
        boolean same=external==geometryDisplay;
        boolean rotated=same && rotation!=geometryRotation;
        boolean changed=!same || rotated || px.x!=geometryWidth || px.y!=geometryHeight;
        boolean temporaryViewer = external == phoneDisplay && wiredRetry.pending();
        if (!temporaryViewer) panel.output(d.getName(),px.x,px.y,Math.round(d.getRefreshRate()));
        if (onlyGeometryChanges && !changed) return;
        geometryDisplay=external; geometryWidth=px.x; geometryHeight=px.y; geometryRotation=rotation;
        if (changed) {
            updateFullscreenGeometry(px,rotated);
            refreshPhoneControls();
            if (rotated && games!=null) games.rotated();
        }
        String profile=screenKey(d);
        // A temporary phone viewer used to bootstrap a wired display must not
        // claim the previous single widget set during the first upgrade.
        if (widgets!=null && !temporaryViewer) {
            String remote=casting()?WirelessDisplay.get(this).screenKey():null;
            widgets.screen(remote!=null ? remote : profile);
        }
        if (panel.screen(profile)) {
            // The screen's own saved values are loaded together with its size: one X resize. A render % still
            // being tried belonged to the screen before and is dropped with it.
            settingsHandler.removeCallbacks(revertRender);
            savedRender=0;
        }
        readCursorShape(); // the hardware cursor's size follows this screen's render %, now loaded
        if (!windows.isEmpty()) ScreenShareActivity.refreshDesktopCursors();
        appDensity(); // also after a UI size or render % change: unchanged values cost nothing
        capDesktop();
        Prefs prefs=((LorieApp)getApplication()).getPrefs(createDisplayContext(d));
        int w=Math.max(1,Math.round(px.x*panel.render/100f)), h=Math.max(1,Math.round(px.y*panel.render/100f));
        String size=w+"x"+h;
        int dpi=Math.round(96*panel.scale/100f);
        if (xHold && xSize!=null && (!size.equals(xSize) || dpi!=xDpi)) {
            // Many fullscreen games never take a new size (Unity keeps its swapchain): the X screen keeps its size
            // and the renderer letterboxes it, input mapped through the same viewport (LorieView.updateViewport).
            // x-fullscreen-off applies this screen's own. Or the WM is asked to leave fullscreen first.
            if (leaveFullscreenOnChange && !leavingFullscreen) {
                leavingFullscreen=true;
                panel.returnSequence++;
                panel.publish();
            }
            Log.i("Xdesx","fullscreen X window: X screen kept at "+xSize+" instead of "+size);
            size=xSize;
            dpi=xDpi;
        }
        xSize=size;
        if(pad!=null)pad.setDesktopScreen(d.getName()+" · "+size.replace("x"," × "));
        xDpi=dpi;
        prefs.displayResolutionMode.put("custom");
        prefs.displayResolutionCustom.put(size);
        // How the desktop is scaled up, the user's choice per screen (XdesxPanelState.filter; the renderer draws 1:1
        // pictures plainly whatever it is)
        prefs.displayFilteringMode.put(new String[]{"bilinear","sharp","fsr","nearest"}[panel.filter]);
        // A kept size must keep its aspect and orientation on the new screen: never stretched or turned.
        prefs.displayStretch.put(false);
        prefs.adjustResolution.put(false);
        prefs.putInt("xdesxDpi",dpi);
        DesktopScale.applyDpi(dpi);
        MainActivity host=MainActivity.getInstance("");
        // LorieView.onMeasure rereads the output dimensions without requesting input focus.
        if(host!=null && host.getDisplay()!=null && host.getDisplay().getDisplayId()==external
                && host.getLorieView()!=null) host.getLorieView().requestLayout();
        Log.i("Xdesx","panel scale="+panel.scale+" render="+size);
        updatePanelEnds();
    }
    private void chooseWallpaper() {
        Intent pick=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("image/*");
        ActivityOptions options=ActivityOptions.makeBasic();
        options.setLaunchDisplayId(Display.DEFAULT_DISPLAY);
        try { startActivityForResult(pick,730,options.toBundle()); }
        catch(RuntimeException unavailable) { error(getString(com.termux.x11.app.R.string.xu_no_image_picker_is_available)); }
    }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data);
        if(widgets!=null && widgets.result(request,result))return;
        if (request == REQUEST_PAIRING_SETTINGS) {
            pairingNotifications.settingsReturned();
            settingsHandler.post(this::advancePairing);
            return;
        }
        if(request!=730 || result!=RESULT_OK || data==null || data.getData()==null) return;
        android.net.Uri uri=data.getData();
        Display d=displays.getDisplay(external);
        if(d==null) return;
        android.graphics.Point size=new android.graphics.Point();d.getRealSize(size);
        new Thread(()->{
            File dir=new File(getFilesDir(),"xd");
            try {
                android.graphics.Bitmap image=android.graphics.ImageDecoder.decodeBitmap(
                    android.graphics.ImageDecoder.createSource(getContentResolver(),uri),(decoder,info,source)->{
                        int w=info.getSize().getWidth(),h=info.getSize().getHeight();
                        double ratio=Math.min(1.,Math.min(4096./Math.max(w,h),Math.max((double)size.x/w,(double)size.y/h)));
                        decoder.setTargetSize(Math.max(1,(int)(w*ratio)),Math.max(1,(int)(h*ratio)));
                        decoder.setAllocator(android.graphics.ImageDecoder.ALLOCATOR_SOFTWARE);
                    });
                File tmp=File.createTempFile("wallpaper",".jpg",dir);
                try {
                    try(FileOutputStream out=new FileOutputStream(tmp)){
                        if(!image.compress(android.graphics.Bitmap.CompressFormat.JPEG,92,out)) throw new IOException(getString(com.termux.x11.app.R.string.xu_the_image_could_not_be_saved));
                    }
                    java.nio.file.Files.move(tmp.toPath(),new File(dir,"wallpaper.jpg").toPath(),java.nio.file.StandardCopyOption.ATOMIC_MOVE,java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                    java.nio.file.Files.write(new File(dir,"wallpaper-mode").toPath(),"fill".getBytes("UTF-8"));
                    java.nio.file.Files.write(new File(dir,"run/wallpaper-update").toPath(),new byte[]{1});
                } finally { image.recycle(); tmp.delete(); }
            } catch(IOException|RuntimeException e){error(getString(com.termux.x11.app.R.string.xu_wallpaper)+e.getMessage());}
        },"xdesx-wallpaper").start();
    }
    private void readCursorShape() {
        File file=new File(getFilesDir(),"xd/run/cursor-image");
        if(!file.isFile() || file.length()>16+256*256*4) return;
        try(java.io.DataInputStream in=new java.io.DataInputStream(new java.io.BufferedInputStream(new java.io.FileInputStream(file)))) {
            int w=in.readInt(),h=in.readInt(),x=in.readInt(),y=in.readInt();
            if(w<1 || h<1 || w>256 || h>256 || x<0 || y<0 || x>=w || y>=h) return;
            int[] pixels=new int[w*h];
            for(int i=0;i<pixels.length;i++){
                int argb=in.readInt(),a=argb>>>24;
                if(a>0 && a<255) {
                    int r=Math.min(255,(argb>>16&255)*255/a),g=Math.min(255,(argb>>8&255)*255/a),b=Math.min(255,(argb&255)*255/a);
                    argb=a<<24|r<<16|g<<8|b;
                }
                pixels[i]=argb;
            }
            android.graphics.Bitmap bitmap=android.graphics.Bitmap.createBitmap(pixels,w,h,android.graphics.Bitmap.Config.ARGB_8888);
            // In X pixels; the screen shows an X pixel as 100/render of its own
            float k=100f/Math.max(25,panel.render);
            if (k!=1f) {
                int sw=Math.max(1,Math.round(w*k)), sh=Math.max(1,Math.round(h*k));
                bitmap=android.graphics.Bitmap.createScaledBitmap(bitmap,sw,sh,true);
                x=Math.min(sw-1,Math.round(x*k)); y=Math.min(sh-1,Math.round(y*k));
            }
            if (castCursor != null) castCursor.shape(bitmap, x, y);
            MainActivity.xdesxShape(android.view.PointerIcon.create(bitmap,x,y));
        } catch(IOException | IllegalArgumentException e){Log.w("Xdesx","cursor image",e);}
    }
    private void setAppearance(int value) {
        // uiMode belongs to the phone. Only apply the selected palette to our own surfaces.
        if (value<0 || value>2) return;
        panel.appearance=value;
        Style.applyAppearance(this, panel.isDark());
        panel.saveOptions();
        applyControllerTheme();
        refreshPhoneControls();
    }
    private void panelAction(String action) {
        if (action.startsWith("x-active-changed")) {
            if (fullWindow == null) games.release();
            linuxApp=action;
            phoneTargets.activeWindowChanged();
            if (mouse!=null) mouse.bridge().targetChanged();
            setLinuxGameCapture(false);
            refreshPhoneControls();
            return;
        }
        if(action.equals("x-fullscreen-on") || action.equals("x-fullscreen-off")) {
            xFullscreen=action.equals("x-fullscreen-on");
            refreshPhoneControls();
            return;
        }
        if(action.equals("x-hold-on") || action.equals("x-hold-off")) {
            xHold=action.equals("x-hold-on");
            leavingFullscreen=false;
            // No fullscreen window left (left, closed, minimized): the X screen takes this screen's own size
            if (!xHold && external>=0) applyDisplay();
            else if (phoneDesktopActive() && !carActive) {
                // Entering fullscreen keeps the X mode but restores aspect fitting immediately.
                LorieView view=DesktopInput.view();
                if (view!=null) view.requestLayout();
            }
            return;
        }
        if(action.startsWith("caret ")) {
            LorieView view=DesktopInput.view();
            String[] fields=action.split(" ");
            if(view!=null) view.setDesktopCaret(Integer.parseInt(fields[1]),Integer.parseInt(fields[2]),Integer.parseInt(fields[3]));
            return;
        }
        if(action.startsWith("notify-")) {
            notificationAction(action.substring(7),external,SystemClock.uptimeMillis()+15000);
            return;
        }
        if(action.startsWith("mac-")) {
            try {if(macProfiles!=null) macProfiles.apply(action);} catch(IllegalArgumentException e){error(e.getMessage());}
            return;
        }
        if (action.startsWith("ime-set-")) {
            String key = action.substring(8);
            IInjector service = injector;
            if (service != null) {
                for (android.view.inputmethod.InputMethodInfo info :
                        getSystemService(android.view.inputmethod.InputMethodManager.class).getEnabledInputMethodList()) {
                    if (!XdesxPanelState.imeKey(info.getId()).equals(key)) continue;
                    new Thread(() -> {
                        try {
                            if (service.selectDesktopIme(info.getId())) {
                                runOnUiThread(this::keyboardEnvironmentChanged);
                                return;
                            }
                        } catch (android.os.RemoteException e) { android.util.Log.w("Xdesx","IME selection",e); }
                        runOnUiThread(() -> panelAction("ime-picker"));
                    }, "xdesx-ime-select").start();
                    return;
                }
            }
            panelAction("ime-picker");
            return;
        }
        if (action.equals("ime-picker")) {
            android.app.Activity host = this;
            for (MainActivity screen : MainActivity.getInstances()) {
                if (!screen.isFinishing() && screen.getDisplay() != null && screen.getDisplay().getDisplayId() == external) {
                    host = screen;
                    break;
                }
            }
            host.getSystemService(android.view.inputmethod.InputMethodManager.class).showInputMethodPicker();
            return;
        }
        if (action.equals("app-density")) {
            appDensity();
            return;
        }
        if (action.startsWith("clock-format-")) {
            panel.clockFormat(Integer.parseInt(action.substring("clock-format-".length())));
            return;
        }
        if (action.startsWith("widgets-")) {
            widgets.command(action.split("-"));
            return;
        }
        if (action.startsWith("audio-")) {
            panel.audioAction(action);
            return;
        }
        if (action.startsWith("volume-")) {
            panel.mediaVolume(Integer.parseInt(action.substring(7)));
            return;
        }
        if (action.equals("wifi-details")) {
            if (!panel.onWifi()) return;
            if (checkSelfPermission(android.Manifest.permission.ACCESS_FINE_LOCATION) != android.content.pm.PackageManager.PERMISSION_GRANTED)
                runtimePermissions.request(REQUEST_WIFI_NAME, android.Manifest.permission.ACCESS_COARSE_LOCATION,
                        android.Manifest.permission.ACCESS_FINE_LOCATION);
            else panel.publish();
            return;
        }
        if(action.equals("exit-desktop")) {endDesktop();return;}
        if(action.equals("cursor-image")) {readCursorShape();return;}
        if(action.equals("wallpaper-pick")) {chooseWallpaper(); return;}
        if(action.equals("font-get")) {UiFont.download(this); return;}
        if(action.equals("font-remove")) {UiFont.remove(this); return;}
        if (action.equals("linux-storage")) { PhoneStorage.settings(this); return; }
        // The battery exemption: a setting the owner grants in the system's one dialog, offered from 性能与电源
        if (action.equals("battery-exempt")) { Background.requestBatteryExemption(this); return; }
        if (action.startsWith("linux-")) {
            if (linux != null && linux.needsLocalNetwork(action.substring(6))) {
                withLocalNetwork("ssh", () -> linux.action(action.substring(6), panel.scale));
            } else if (linux != null) linux.action(action.substring(6),panel.scale);
            return;
        }

        if (action.startsWith("full-")) {
            if (fullWindow==null) toggleWindow(windows.get(action.substring(5)));
            return;
        }
        if (action.equals("recover")) {
            settingsHandler.removeCallbacks(revertRender);
            savedRender=0; panel.render=100; panel.scale=100; panel.save(); applyDisplay();
            appDensity(); // already done unless applyDisplay found no screen
            return;
        }
        String[] parts=action.split("-",2);
        int value=Integer.parseInt(parts[1]);
        switch(parts[0]) {
            case "rotate":
                if (panel.rotation < 0 || injector == null) return;
                settingsHandler.removeCallbacks(revertRotation);
                if (hdmiRotation.preview(value)) settingsHandler.postDelayed(revertRotation,15000);
                else error(getString(com.termux.x11.app.R.string.xu_rotation_failed));
                panel.rotation=hdmiRotation.angle();
                panel.publish();
                return;
            case "keepRotation":
                if (hdmiRotation.keep(value)) settingsHandler.removeCallbacks(revertRotation);
                return;
            case "lang":
                panel.language=value; panel.saveOptions();
                if (linux != null) linux.regionSourceChanged();
                ((XdesxApp)getApplication()).refreshLanguage();
                refreshPhoneControls();
                return;
            case "appearance":
                setAppearance(value); return;
            case "mouse": panel.mouseSpeed=value; panel.saveOptions(); return;
            case "pad": panel.padSpeed=value; panel.saveOptions(); return;
            case "limit": panel.limit=value; panel.saveOptions(); return;
            case "filter": if (savedRender!=0) revertRender.run();
                panel.filter=value; panel.save(); applyDisplay(); panel.publish(); return;
            case "fps": if (savedRender!=0) revertRender.run(); // save() must not keep a render % on trial
                panel.fps=value; panel.save(); capDesktop(); return;
            case "reverse":
                panel.reverse=value==1;
                pad.setNaturalScroll(panel.reverse);
                panel.saveOptions();
                WirelessDisplay.get(this).scrollDirectionChanged();
                return;
            case "remember": panel.remember=value==1; panel.saveOptions(); return;
        }
        if (parts[0].equals("confirm")) {
            if (savedRender!=0 && panel.render==value) {
                settingsHandler.removeCallbacks(revertRender);
                savedRender=0;
                panel.save();
            }
        } else if (parts[0].equals("scale")) {
            if (savedRender!=0) revertRender.run();
            panel.scale=value;
            panel.save();
            applyDisplay();
            appDensity(); // already done unless applyDisplay found no screen
        } else if (parts[0].equals("render") && panel.render!=value) {
            if (savedRender==0) savedRender=panel.render;
            panel.render=value;
            applyDisplay();
            panel.publish();
            settingsHandler.removeCallbacks(revertRender);
            settingsHandler.postDelayed(revertRender,15000);
        }
    }
    public void onDisplayAdded(int id) { place(); updateDesktopRefresh(); }
    public void onDisplayChanged(int id) {
        if (id==Display.DEFAULT_DISPLAY) updateDesktopRefresh();
        if(id==external && external>0 && panel!=null) {
            if (injector!=null && desktopNative && TargetDisplay.isWired(displays.getDisplay(id))) {
                try { injector.wiredDisplayChanged(id); }
                catch (RemoteException e) { Log.w("Xdesx","wired display change",e); }
            }
            applyDisplay(true);
            int angle=hdmiRotation.angle();
            if (angle!=panel.rotation) { panel.rotation=angle; panel.publish(); }
        }
        if (controls!=null && getDisplay()!=null && id==getDisplay().getDisplayId()) sizePhoneScreen();
    }
    public void onDisplayRemoved(int id) {
        wiredRetry.disconnected(id);
        if (wiredRetry.targets(id) || awaitingViewer==id) place();
        updateDesktopRefresh();
        if (id==external) {
            games.exit();
            recorder.source(-1,null);
            panel.outputDetached();
            cancelDesktopGestures();
            padCycle.finish(true);
            if (pad!=null) pad.cancel();
            router.cancelAll();
            // The old display may never deliver the up events after a hot unplug.
            if (screenPressed) { input.button(1,false); screenPressed=false; }
            if (mouse!=null) mouse.releaseMouse();
            input.resetCapturedKeys();
        }
        // A cast is another external output. Preserve the viewer task and reattach
        // its surface using the same lifecycle as a physical display removal.
        if (id==castDisplay) {
            castDisplay=Display.INVALID_DISPLAY;
            settingsHandler.removeCallbacks(followCastCursor);
            if (castCursor != null) castCursor.follow(-1, null);
        }
        if (external==id && !isFinishing() && !isDestroyed()) {
            if (switching) return; // The transition callback rechecks its captured output.
            releasePhoneKeys(-1);
            if (functionKeys!=null) functionKeys.release();
            if (fullWindow!=null) {
                fullWindow.outputRemoved(id);
                fullWindow=null;
            }
            if (id!=phoneDisplay && output()==null) {
                returningFromHdmi=true;
                MainActivity host=MainActivity.getInstance("");
                if (host!=null && !host.isFinishing() && !host.isDestroyed())
                    returnViewerToPhoneDesktop(host.getTaskId());
            }
            gamePassthrough=false;
            external=Display.INVALID_DISPLAY;
            ((XdesxApp)getApplication()).activeDesktopDisplay=external;
            desktopNative=false;
            MainActivity.xdesxHardwareCursor(false);
            if (connection!=null && connection.binder!=null && !connection.binder.isBinderAlive()) connection.lost();
            if (injector!=null) try {injector.routeXdesxdesxtop(-1);}
            catch(RemoteException e){Log.w("Xdesx","release detached HDMI input",e);}
            syncDesktopKeys();
            refreshPhoneControls();
            if (output()!=null) place();
            else if (id!=phoneDisplay) {
                startPhoneDesktop();
                settingsHandler.removeCallbacks(recoverHiddenController);
                settingsHandler.postDelayed(recoverHiddenController,900);
            }
            else {
                phoneDisplay=Display.INVALID_DISPLAY;
                ((XdesxApp)getApplication()).phoneDesktopId=phoneDisplay;
                phoneMode=false;
                boundPhoneDisplay=Display.INVALID_DISPLAY;
                LorieView.clearPhoneOutput();
                phoneViewport.setVisibility(View.GONE);
                restorePhoneDesktop=true;
                restorePhoneIfReady();
            }
        }
    }
    private void error(String s) {
        Log.e("Xdesx",s);
        runOnUiThread(() -> Toast.makeText(this,s,Toast.LENGTH_LONG).show());
    }
    private XdesxWindow notificationWindow(String pkg,int user) {
        for (XdesxWindow window:windows.values()) if (window.matchesNotification(pkg,user)) return window;
        return null;
    }

    private int androidWindowCount() {
        int count=0;
        for (XdesxWindow window:windows.values()) if (!window.mac()) count++;
        return count;
    }

    private boolean androidLimitReached() {
        return panel.limit>0 && androidWindowCount()>=panel.limit;
    }

    private void notificationAction(String action,int desktop,long deadline) {
        if (isFinishing() || isDestroyed() || desktop!=external) return;
        // The panel may be up before package enumeration finishes. Resolve
        // the notification again when its app can actually be launched.
        if (action.startsWith("open-") && runtime!=null && runtime.catalogPending() &&
                SystemClock.uptimeMillis()<deadline) {
            settingsHandler.postDelayed(()->notificationAction(action,desktop,deadline),100);
            return;
        }
        notifications.action(action);
    }

    private boolean openNotification(android.service.notification.StatusBarNotification notification) {
        android.app.PendingIntent intent=notification.getNotification().contentIntent;
        String pkg=notification.getPackageName();
        int user=notification.getUser().hashCode();
        if (intent==null || !pkg.equals(intent.getCreatorPackage()) || !notification.getUser().equals(intent.getCreatorUserHandle())
                || external<0 || switching || fullWindow!=null || runtime==null || injector==null || isFinishing()) {
            error(getString(com.termux.x11.app.R.string.xu_notification_open_failed));
            return false;
        }
        if (notificationWindow(pkg,user)==null && androidLimitReached()) {
            error(getString(com.termux.x11.app.R.string.xu_window_limit,panel.limit));
            return false;
        }
        if (!runtime.requestAppWindow(pkg,user)) {
            error(getString(com.termux.x11.app.R.string.xu_notification_open_failed));
            return false;
        }
        awaitNotificationWindow(pkg,user,intent,external,SystemClock.uptimeMillis()+15000);
        return true;
    }

    // ---- for OpenPlatform, on the main thread. The static ones take null when there is no desktop.

    /** The X screen's size, null without a desktop. */
    static int[] desktopSize(XdesxActivity desktop) {
        if (desktop==null || desktop.external<0 || desktop.xSize==null) return null;
        String[] size=desktop.xSize.split("x");
        return new int[]{Integer.parseInt(size[0]),Integer.parseInt(size[1])};
    }
    /** Opens a window that takes over the app an agent worked. Null, or why not. */
    static String showPlatformApp(XdesxActivity desktop,String app,int width,int height,boolean quiet) {
        if (desktop==null || desktop.external<0 || desktop.switching || desktop.runtime==null || desktop.injector==null
                || desktop.isFinishing()) return "DESKTOP_NOT_RUNNING";
        if (desktop.fullWindow!=null) return "DESKTOP_IS_FULLSCREEN";
        String pkg=TaskMover.packageOf(app);
        int user=TaskMover.userOf(app);
        desktop.agentApp=app;
        desktop.agentShown=SystemClock.uptimeMillis();
        // An older window of the app would only be brought forward
        if (desktop.notificationWindow(pkg,user)!=null) return "WINDOW_ALREADY_OPEN";
        if (desktop.androidLimitReached()) return "WINDOW_LIMIT";
        return desktop.runtime.requestAppWindow(pkg,user,width+"x"+height,quiet) ? null : "DESKTOP_NOT_RUNNING";
    }
    /** The size the desktop keeps for an app's window, without its title bar: panel-layout.h writes it, wm/frame.h applies it. */
    static int[] keptSize(XdesxActivity desktop,String pkg) {
        int[] screen=desktopSize(desktop);
        if (screen==null || !desktop.panel.remember) return null;
        try {
            StringBuilder name=new StringBuilder();
            for (byte b:java.security.MessageDigest.getInstance("SHA-256").digest(pkg.getBytes(java.nio.charset.StandardCharsets.UTF_8)))
                name.append(String.format(java.util.Locale.ROOT,"%02x",b));
            File file=new File(desktop.getFilesDir(),"xd/config/layout/"+desktop.panel.layoutKey+"/"+name);
            if (!file.isFile()) return null;
            String[] saved=new String(java.nio.file.Files.readAllBytes(file.toPath()),java.nio.charset.StandardCharsets.US_ASCII).trim().split(" ");
            // The X server's modes are multiples of 8 wide. The panel is on top.
            int scale=desktop.panel.scale, title=(32*scale+50)/100, width=screen[0]&~7, height=screen[1]-(42*Math.max(100,scale)+50)/100;
            if (!saved[4].equals("1")) { // not maximized
                width=Math.min(width,Integer.parseInt(saved[2]));
                height=Math.min(height,Integer.parseInt(saved[3]));
            }
            height-=title;
            return width<100 || height<100 ? null : new int[]{width,height};
        } catch (IOException | java.security.GeneralSecurityException | RuntimeException e) {
            Log.w("Xdesx","kept window size",e);
            return null;
        }
    }
    static final String USER_TYPING="USER_TYPING";
    private String agentApp;
    private long agentShown;
    /**
     * Used in the last seconds, or an Android window has the keyboard, whose keys do not pass here - other than the one
     * an agent just put there, until the user does something.
     */
    private boolean inUse() {
        long last=LorieView.lastInput;
        for (XdesxWindow window:windows.values()) if (window.ownsAndroidEditor() && !(agentApp!=null && last<agentShown
                && window.matchesNotification(TaskMover.packageOf(agentApp),TaskMover.userOf(agentApp)))) return true;
        return SystemClock.uptimeMillis()-last<10_000;
    }
    /** @param quiet not while the user works on the desktop: a new window or tab would take the keyboard */
    static String openLinuxFile(XdesxActivity desktop,String path,boolean quiet) {
        if (desktop==null || desktop.external<0 || desktop.linux==null) return "DESKTOP_NOT_RUNNING";
        boolean app=path.matches("[^/]+\\.desktop"); // an installed app, by name
        if (!(app || path.startsWith("/")) || path.matches("(?s).*[\\p{Cc}].*")) return "INVALID_PATH";
        if (quiet && desktop.inUse()) return USER_TYPING;
        if (app) desktop.linux.openApp(path,desktop.panel.scale); else desktop.linux.open(path);
        return null;
    }

    private void awaitNotificationWindow(String pkg,int user,android.app.PendingIntent intent,int desktop,long deadline) {
        if (isDestroyed() || isFinishing()) return;
        XdesxWindow window=notificationWindow(pkg,user);
        if (external==desktop && !switching && fullWindow==null) {
            if (window!=null && window.notificationReady()) {
                new Thread(()->{
                    try {
                        while (true) {
                            int result=window.sendNotification(intent);
                            if (result==XdesxWindow.OPEN_SENT) return;
                            if (result!=XdesxWindow.WAIT_FOR_TASK || SystemClock.uptimeMillis()>=deadline) break;
                            SystemClock.sleep(180);
                        }
                    } catch (RemoteException | RuntimeException e) { Log.w("Xdesx","open notification",e); }
                    runOnUiThread(()->{if(!isDestroyed() && !isFinishing()) error(getString(com.termux.x11.app.R.string.xu_notification_open_failed));});
                },"xdesx-open-notification").start();
                return;
            }
            if (SystemClock.uptimeMillis()<deadline) {
                settingsHandler.postDelayed(()->awaitNotificationWindow(pkg,user,intent,desktop,deadline),100);
                return;
            }
        }
        error(getString(com.termux.x11.app.R.string.xu_notification_open_failed));
    }

    private final Set<String> resizeRequests=new HashSet<>();
    private void prepareResizedApp(String key,String component, java.util.function.IntConsumer reply) {
        int slash=component.indexOf('/'), at=component.lastIndexOf('@');
        String pkg=component.substring(0,slash);
        int user=at>slash?Integer.parseInt(component.substring(at+1)):android.os.Process.myUserHandle().hashCode();
        String id=pkg+(at>slash?component.substring(at):"");
        String revision;
        try {
            revision=new String(java.nio.file.Files.readAllBytes(new File(getFilesDir(),"xd/config/android-dpi/"+id).toPath()),
                    java.nio.charset.StandardCharsets.US_ASCII).trim();
        } catch(IOException e){reply.accept(0);return;}
        android.content.SharedPreferences applied=getSharedPreferences("window-size-applied",MODE_PRIVATE);
        if(revision.equals(applied.getString(id,""))){reply.accept(1);return;}
        if(!resizeRequests.add(id)){reply.accept(0);return;}
        java.util.function.IntConsumer finish=result->{resizeRequests.remove(id);reply.accept(result);};
        openInjector();
        IInjector service=injector;
        if(service==null || pkg.equals(getPackageName())){finish.accept(0);return;}
        class Restart {
            void run(boolean confirmed){
                boolean local=windows.values().stream().anyMatch(w->w.matchesNotification(pkg,user));
                new Thread(()->{
                    int result=-1;
                    try { result=local && !confirmed?1:service.restartResizedApp(pkg,user,confirmed); }
                    catch(RemoteException e){Log.w("Xdesx","restart resized app",e);}
                    int status=result;
                    runOnUiThread(()->{
                        if(isFinishing() || isDestroyed()){finish.accept(0);return;}
                        if(status==1){
                            android.app.AlertDialog dialog=new android.app.AlertDialog.Builder(XdesxActivity.this)
                                .setMessage(com.termux.x11.app.R.string.xu_restart_size_windows)
                                .setNegativeButton(android.R.string.cancel,(d,b)->finish.accept(0))
                                .setPositiveButton(com.termux.x11.app.R.string.xu_restart_size_confirm,(d,b)->run(true))
                                .setOnCancelListener(d->finish.accept(0)).create();
                            dialog.show();
                        } else if(status==0){
                            for(XdesxWindow w:windows.values()) if(w.matchesNotification(pkg,user)) w.stop();
                            // Only a successful subsequent Activity launch acknowledges this revision.
                            pendingSizeLaunches.put(key,revision);
                            settingsHandler.postDelayed(()->{
                                if(pendingSizeLaunches.remove(key)!=null) resizeRequests.remove(id);
                            },30000);
                            reply.accept(2);
                        } else {
                            error(getString(com.termux.x11.app.R.string.xu_restart_size_failed));
                            finish.accept(0);
                        }
                    });
                },"xdesx-size-restart").start();
            }
        }
        new Restart().run(false);
    }
    private final Map<String,String> pendingSizeLaunches=new HashMap<>();
    private void openWindow(String key,String app,long deadline) {
        if (isDestroyed()) return;
        if ("action".equals(key)) { panelAction(app); return; }
        if (key==null || !key.matches("[0-9a-f]{32}") || app==null || windows.containsKey(key)) return;
        String mac = "/" + XdesxMacActivity.class.getName();
        if ((app.endsWith(mac) || app.contains(mac + "#")) && !ShellActivation.networkAllowed(this)) {
            int display = external;
            withLocalNetwork(key, () -> {
                if (external == display) openWindow(key, app, SystemClock.elapsedRealtime() + 25000);
            });
            return;
        }
        openInjector();
        if (injector==null || MainActivity.verifiedServer==null) {
            if (SystemClock.elapsedRealtime()<deadline) {
                new Handler(Looper.getMainLooper()).postDelayed(() -> openWindow(key,app,deadline),250);
            } else error("X server or shell input service unavailable");
            return;
        }
        XdesxWindow w = new XdesxWindow(getApplicationContext(),MainActivity.verifiedServer,injector,key,app,
            () -> runOnUiThread(() -> {
                XdesxWindow requested=windows.get(key);
                if (fullWindow==null || (requested!=null && requested.awaitingHdmi())) toggleWindow(requested);
            }),
            () -> runOnUiThread(() -> {
                XdesxWindow closed=windows.remove(key);
                if (closed!=null && closed==fullWindow) {
                    games.exit();
                    recorder.source(-1,null);
                    recordableWindow = -1;
                    cancelDesktopGestures();
                    fullWindow=null;
                    applyPhoneDensity(phoneDensity());
                    bindPhoneSurface(false); // the renderer draws into phoneScreen again, as after a toggle
                    gamePassthrough=false; refreshPhoneControls(); syncDesktopKeys(); capture();
                }
                panel.opened=androidWindowCount(); panel.publish();
            }));
        if (!w.mac() && androidLimitReached()) { error(getString(com.termux.x11.app.R.string.xu_window_limit,panel.limit)); return; }
        String identity=w.sizeIdentity();
        String revision=pendingSizeLaunches.get(key);
        if(revision!=null) w.onStarted=()->runOnUiThread(()->{
            if(pendingSizeLaunches.remove(key)!=null){
                getSharedPreferences("window-size-applied",MODE_PRIVATE).edit().putString(identity,revision).apply();
                resizeRequests.remove(identity);
            }
        });
        w.density(Math.round(160*panel.scale/100f),panel.render);
        windows.put(key,w);
        updateDesktopRefresh();
        w.setRefreshPaused(refreshPaused);
        panel.opened=androidWindowCount(); panel.publish();
        w.start();
        ((XdesxApp)getApplication()).windowOpened();
    }
    private boolean routeUncapturedMouse(MotionEvent e) {
        if (mouse==null || external<0 || !e.isFromSource(InputDevice.SOURCE_MOUSE)) return false;
        // A newly connected mouse can hit the phone during the display focus transition.
        capture();
        return mouse.mouseBeforeCapture(e);
    }
    @Override public boolean dispatchTouchEvent(MotionEvent e) {
        if (e.getActionMasked()==MotionEvent.ACTION_CANCEL) padCycle.finish(true);
        if (e.isFromSource(InputDevice.SOURCE_TOUCHSCREEN)) {
            int phase=e.getActionMasked();
            if(phase==MotionEvent.ACTION_DOWN){
                touching=true;
                settingsHandler.removeCallbacks(dimPhone);
                waking=blankScreen!=null && blankScreen.getVisibility()==View.VISIBLE;
                if(waking) wakePhone();
            }
            boolean consumeWake=waking;
            if(phase==MotionEvent.ACTION_UP || phase==MotionEvent.ACTION_CANCEL){
                touching=false; waking=false;
                armPhoneTimeout();
            }
            if(consumeWake) return true;
            if (phase==MotionEvent.ACTION_DOWN && windowCapture!=null) {
                leavingGameTouch=true;
                stopWindowCapture();
            }
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN && gamePassthrough &&
                    pad != null && e.getY() < pad.getBottom() + ((View)pad.getParent()).getTop()) {
                leavingGameTouch = true;
                setGame(false);
            }
            if (leavingGameTouch) {
                if (e.getActionMasked() == MotionEvent.ACTION_UP || e.getActionMasked() == MotionEvent.ACTION_CANCEL)
                    leavingGameTouch = false;
                return true;
            }
        }
        if (gamePassthrough || windowCapture!=null) return super.dispatchTouchEvent(e);
        return routeUncapturedMouse(e) || super.dispatchTouchEvent(e);
    }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        return (!gamePassthrough && windowCapture==null && routeUncapturedMouse(e)) || super.dispatchGenericMotionEvent(e);
    }
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        return (!phoneImeVisible && routePhoneKey(e)) || super.dispatchKeyEvent(e);
    }
    // Only the Activity fallback uses these events. The grabbed keyboard reader owns its
    // own device state. Keep the original KeyEvent so a synthetic up retains its layout.
    private final Map<Long,KeyEvent> phoneKeys=new HashMap<>();
    private void releasePhoneKeys(int device) {
        for (Iterator<KeyEvent> it=phoneKeys.values().iterator();it.hasNext();) {
            KeyEvent held=it.next();
            if (device>=0 && held.getDeviceId()!=device) continue;
            it.remove();
            deliverPhoneKey(KeyEvent.changeAction(held,KeyEvent.ACTION_UP));
        }
    }
    private boolean routePhoneKey(KeyEvent e) {
        if (loginEditorFocused()) return !InputInjector.mediaKey(e.getKeyCode());
        int scan=e.getScanCode(), action=e.getAction();
        if (windowCapture!=null || external<0 || scan<=0 || e.getKeyCode()==KeyEvent.KEYCODE_BACK || InputInjector.mediaKey(e.getKeyCode()) ||
                (action!=KeyEvent.ACTION_DOWN && action!=KeyEvent.ACTION_UP)) return false;
        long id=((long)e.getDeviceId()<<32) | (scan & 0xffffffffL);
        if (action==KeyEvent.ACTION_UP) {
            if (phoneKeys.remove(id)==null) return false;
        } else {
            if (switching || gamePassthrough) return false;
            if (e.getRepeatCount()>0 || phoneKeys.putIfAbsent(id,new KeyEvent(e))!=null) return true;
        }
        deliverPhoneKey(e);
        if(action==KeyEvent.ACTION_UP && functionKeys!=null)functionKeys.chordUsed();
        return true;
    }
    private void deliverPhoneKey(KeyEvent e) {
        if (loginEditorFocused()) return;
        if (fullWindow!=null && fullWindow.mac() && ScreenShareActivity.sendPhysical(external,e)) return;
        boolean down=e.getAction()==KeyEvent.ACTION_DOWN;
        // A key that is not a character can move the caret: the text bridge forgets what it typed (INPUT.md §5.3)
        if (down && mouse!=null && InputInjector.metaOf(e.getScanCode())==0) mouse.bridge().forgetSoon();
        if (!nativeInput(4,e.getScanCode(),down?1:0)) input.key(e.getScanCode(),down);
    }
    @Override protected void onPause() {
        if (games!=null) games.pause();
        padCycle.finish(true);
        settingsHandler.removeCallbacks(cycleLetGo);
        if (pad!=null) pad.cancel();
        if(functionKeys!=null)functionKeys.release();
        router.cancelAll();
        if(phoneViewport!=null)phoneViewport.cancelGestures();
        if (manualIme!=null) {
            cancelManualIme();
            restorePhoneIme();
        }
        phoneResumed=false; touching=false; waking=false;
        phoneImeFocus.sync(getWindow(),false);
        visibleIme.keepOwner(-1);
        releaseMacKeyboard();
        settingsHandler.removeCallbacks(dimPhone);
        wakePhone();
        leavingGameTouch=false;
        releasePhoneKeys(-1);
        super.onPause();
    }
    @Override protected void desktopBack() {
        if (games!=null && games.active()) { games.back(); return; }
        // Dialogs consume Back themselves. At the touchpad root keep the desktop session alive.
        getWindow().getInsetsController().hide(WindowInsets.Type.ime());
    }
    private android.widget.EditText boundMacField;
    private Object boundMacFocus;
    private boolean macKeyboardPending;
    private android.widget.EditText focusedMacField() {
        XdesxWindow target=phoneInputTarget();
        if (!phoneResumed || switching || gamePassthrough || external<0 || target==null ||
                (target!=fullWindow && !target.ownsAndroidEditor())) return null;
        return target.loginField();
    }

    private void syncMacKeyboard() {
        android.widget.EditText next=focusedMacField();
        XdesxWindow target=phoneInputTarget();
        if (next==boundMacField && (next==null || (target!=null && boundMacFocus==target.loginFocus()))) return;
        releaseMacKeyboard();
        if (next!=null && !ImePlacement.hasPhysicalKeyboard()) showMacKeyboard(next);
    }

    private void releaseMacKeyboard() {
        if (boundMacField==null) return;
        boundMacField=null;
        boundMacFocus=null;
        macKeyboardPending=false;
        mouse.removeCallbacks(openMacKeyboard);
        mouse.revokeMacInput();
        if (mouse.hasWindowFocus()) {
            getWindow().getInsetsController().hide(WindowInsets.Type.ime());
            getSystemService(android.view.inputmethod.InputMethodManager.class).restartInput(mouse);
        }
    }

    void showMacKeyboard(android.widget.EditText field) {
        XdesxWindow target=phoneInputTarget();
        if (target==null || field==null || field!=focusedMacField() || mouse==null) return;
        if (boundMacField!=field) releaseMacKeyboard();
        boundMacField=field;
        boundMacFocus=target.loginFocus();
        macKeyboardPending=true;
        wakePhone();
        // The virtual app may have taken display focus on the same pointer-down.
        if (injector!=null && getDisplay()!=null && getDisplay().getDisplayId()==Display.DEFAULT_DISPLAY)
            try { injector.focusDisplay(Display.DEFAULT_DISPLAY); }
            catch (RemoteException e) { Log.w("Xdesx","focus phone keyboard",e); }
        postMacKeyboard();
    }

    private void postMacKeyboard() {
        mouse.removeCallbacks(openMacKeyboard);
        mouse.post(openMacKeyboard);
    }

    private final Runnable openMacKeyboard=() -> {
        if (!macKeyboardPending || boundMacField==null || boundMacField!=focusedMacField() ||
                !mouse.isAttachedToWindow() || !mouse.hasWindowFocus() || !mouse.requestFocus()) return;
        macKeyboardPending=false;
        showControllerIme();
    };

    private void showControllerIme() {
        android.view.inputmethod.InputMethodManager ime=getSystemService(android.view.inputmethod.InputMethodManager.class);
        ime.restartInput(mouse);
        ime.showSoftInput(mouse,android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
        getWindow().getInsetsController().show(WindowInsets.Type.ime());
    }

    private void restorePhoneIme() {
        if (injector!=null) try {injector.xdesxRestorePhoneIme();}
        catch(RemoteException e){Log.w("Xdesx","restore input method route",e);}
    }

    // Only the toolbar may initiate this focus transfer. Android apps keep
    // their own IME behavior, including when a show request is cancelled.
    private void togglePhoneKeyboardFromToolbar() {
        if (switching || gamePassthrough || external<0) return;
        if (manualIme!=null) return;
        if (phoneImeVisible) {
            macKeyboardPending=false;
            // The phone owns a toolbar show request even after focus returns to
            // the editor. Only app-initiated keyboards need a scoped dismissal.
            if (phoneImeFocus.lent()) {
                XdesxWindow editor=XdesxWindow.focused();
                WindowInsets current=getWindow().getDecorView().getRootWindowInsets();
                long now=SystemClock.uptimeMillis();
                if (injector!=null && editor!=null && editor.ownsAndroidEditor() && !editor.mac() &&
                        current!=null && current.isVisible(WindowInsets.Type.ime()) &&
                        current.getInsets(WindowInsets.Type.ime()).bottom>0 && visibleIme.dismiss(editor.displayId(),now)) {
                    if (visibleIme.manual()) getWindow().getInsetsController().hide(WindowInsets.Type.ime());
                    else {
                        try {injector.xdesxDismissWindowIme(editor.displayId(),now);}
                        catch(RemoteException e){Log.w("Xdesx","dismiss window keyboard",e);}
                    }
                } else getWindow().getInsetsController().hide(WindowInsets.Type.ime());
                return;
            }
            getWindow().getInsetsController().hide(WindowInsets.Type.ime());
            restorePhoneIme();
            return;
        }
        XdesxWindow target=phoneInputTarget();
        if (target!=null && target.loginEditor()) {
            showMacKeyboard(target.loginField());
            return;
        }
        if (target!=null && target.androidEditor()) {
            if (injector==null) return;
            if (!target.mac() && phoneResumed && windowCapture==null &&
                    (target==fullWindow || target.ownsAndroidEditor()) &&
                    mouse.isAttachedToWindow() && mouse.getDisplay().getDisplayId()==Display.DEFAULT_DISPLAY) {
                WindowInsets current=mouse.getRootWindowInsets();
                if (current==null || current.isVisible(WindowInsets.Type.ime())) return;
                manualEditor=target;
                manualDisplay=phoneInputDisplay(target);
                manualIme=new PhoneImeFocus.Manual(mouse,()->transferManualIme(true),()->transferManualIme(false));
                phoneImeFocus.sync(getWindow(),false);
                manualIme.start();
                return;
            }
            try {
                int mode=injector.xdesxRequestPhoneIme(target.displayId());
                if (mode>=0) return;
            } catch (RemoteException e) { Log.w("Xdesx","place phone keyboard",e); }
            // The Android editor owns composition. Do not bind its password or composing
            // text to the controller if the editor disappeared during a window switch.
            return;
        }
        if (mouse.requestFocus()) showControllerIme();
    }
    private void endDesktop() {
        ((XdesxApp)getApplication()).editorHostDisplay(-1);
        if (isFinishing()) return;
        // Now, not in onDestroy: xdesx can be opened again before this activity is destroyed
        ((XdesxApp)getApplication()).forgetDeniedOutputs();
        // The HDMI surface and phone controller belong to separate Android tasks.
        for (MainActivity screen : new java.util.ArrayList<>(MainActivity.getInstances())) {
            if (screen.getIntent().getBooleanExtra("xdesx_quiet", false))
                screen.finishAndRemoveTask();
        }
        finishAndRemoveTask();
    }
    private void confirmEndDesktop() {
        controls.confirmEnd(this::endDesktop);
    }
    @Override protected void onResume(){super.onResume();UiFont.publish(this);if(panel!=null){Style.applyAppearance(this,panel.isDark());panel.publish();refreshPhoneControls();}if(linux!=null)linux.storageStatus();phoneResumed=true;
        if (connection==null) {
            controllerFailures=0;
            // Returning from Shizuku's permission prompt must not start another wireless attempt.
            if (recovery == null) AppSession.get(this).activateIfPaired();
            refreshActivation();
        }
        if (pairingNotifications.needsCheck()) settingsHandler.post(this::advancePairing);
        restorePhoneIfReady();
        syncPhoneImeFocus(wantedRoute());
        offerUpdate();
        syncMacKeyboard();
        armPhoneTimeout();if(notifications!=null)notifications.refresh();}
    @Override protected void onDestroy() {
        if (games!=null) games.exit();
        if (recorder!=null) recorder.close();
        if(widgets!=null)widgets.close();
        LorieView.hideDesktop(0); // static: must not outlive this controller at 5 fps
        stopWindowCapture();
        ScreenShareActivity.setDesktopMediaPaused(false);
        if (refreshPaused && refreshServer!=null) try {
            refreshServer.setDesktopRefreshPaused(false);
        } catch (RemoteException e) { Log.w("Xdesx","restore desktop refresh",e); }
        setLinuxGameCapture(false);
        settingsHandler.removeCallbacks(verifyPhoneSurface);
        clearViewerWait();
        settingsHandler.removeCallbacks(recoverHiddenController);
        if (MainActivity.returnDesktopViewer==returnViewer) MainActivity.returnDesktopViewer=null;
        ((XdesxApp)getApplication()).editorHostDisplay(-1);
        ((XdesxApp)getApplication()).observeDesktop(null);
        settingsHandler.removeCallbacks(revertRotation);
        hdmiRotation.detach();
        desktopKeys=null;
        keyRoute=KeyRoute.ANDROID;
        input.resetCapturedKeys();
        settingsHandler.removeCallbacks(revertRender);
        settingsHandler.removeCallbacks(dimPhone);
        ((XdesxApp)getApplication()).activeDesktopDisplay=Display.INVALID_DISPLAY;
        settingsHandler.removeCallbacks(followCastCursor);
        cancelDesktopGestures();
        setCarViewport(null);
        WirelessDisplay.get(this).setWebInput(null, null);
        if (castCursor != null) { castCursor.close(); castCursor = null; }
        if(cast!=null)cast.close();
        AppUpdate.get(this).removeListener(updateChanged);
        controls.close();
        AudioRoute.get(this).detachInjector();
        AudioRoute.get(this).setWireless(false);
        AudioRoute.get(this).setCar(false);
        gamePassthrough=false;
        if(notifications!=null) notifications.close();
        if(macProfiles!=null) macProfiles.close();
        if(panel!=null) panel.close();
        if (((XdesxApp)getApplication()).desktopController==this) {
            ((XdesxApp)getApplication()).desktopController=null;
            if (isFinishing()) ((XdesxApp)getApplication()).forgetDeniedOutputs(); // swiped away from the recents
        }
        displays.unregisterDisplayListener(this);
        ((XdesxApp)getApplication()).phoneDesktopId=-1;
        devices.unregisterInputDeviceListener(this);
        settingsHandler.removeCallbacks(cycleLetGo);
        router.cancelAll();
        watchKeyboardEditor(null);
        settingsHandler.removeCallbacks(refreshKeyboardLayouts);
        if (linux != null) linux.close();
        if(runtime!=null) runtime.close();
        MainActivity.xdesxHardwareCursor(false);
        if(mouse!=null) mouse.releasePointerCapture();
        for (XdesxWindow w:windows.values()) w.stop();
        if (injector!=null) {
            HdmiScale.restore(this,injector,external);
            if(phoneDisplay>=0) {
                try {injector.releaseXdesxDisplay(phoneDisplay);} catch(RemoteException | RuntimeException e){Log.w("Xdesx","release phone desktop",e);}
                phoneDisplay=-1;
            }
            try { injector.shutdown(); } catch(RemoteException e) { Log.w("Xdesx","shutdown",e); }
        }
        if (phoneSink!=null) phoneSink.close();
        if (connection!=null) { connection.close(); connection=null; }
        dismissRecovery();
        AppSession.get(this).removeSourceObserver(activationChanged);
        settingsHandler.removeCallbacks(activationChanged);
        settingsHandler.removeCallbacks(checkSetup);if(activation!=null) activation.close();
        ((XdesxApp)getApplication()).clipboardInjector(null);
        super.onDestroy();
    }
}
