package com.termux.x11;

import android.annotation.SuppressLint;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Matrix;
import android.graphics.Point;
import android.graphics.PointF;
import android.graphics.Rect;
import android.graphics.RectF;
import android.opengl.GLES20;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.text.Editable;
import android.text.InputType;
import android.util.AttributeSet;
import android.util.Log;
import android.util.Rational;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Display;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowInsets;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.CursorAnchorInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.view.inputmethod.SurroundingText;

import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.core.math.MathUtils;

import com.termux.x11.input.InputStub;
import com.termux.x11.utils.SamsungDexUtils;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Set;
import java.util.regex.PatternSyntaxException;

import static java.nio.charset.StandardCharsets.UTF_8;

import dalvik.annotation.optimization.CriticalNative;
import dalvik.annotation.optimization.FastNative;

@Keep @SuppressLint("WrongConstant")
@SuppressWarnings("deprecation")
public class LorieView extends SurfaceView implements InputStub {
    private float rendererZoom = 100f;
    private static final Rect NO_INSETS = new Rect();

    public interface Callback {
        void inputTransformChanged(int screenWidth, int screenHeight, Matrix inputTransform);
    }

    private ClipboardManager clipboard;
    private long lastClipboardTimestamp = System.currentTimeMillis();
    private long mNativeContext;
    private boolean clipboardSyncEnabled = false;
    private boolean hardwareKbdScancodesWorkaround = false;
    private final InputMethodManager mIMM = (InputMethodManager)getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
    private final MainActivity activity = MainActivity.findActivity(getContext());
    private Callback mCallback;
    private final Point p = new Point();
    private final Rect contentInsets = new Rect();
    private final Rect availableRect = new Rect();
    private final Rect viewport = new Rect();
    private final Rect inputViewport = new Rect();
    private int obscuredBottom = 0;
    private final Matrix inputTransform = new Matrix();
    private float inputSourceLeft = 0.f, inputSourceTop = 0.f;
    private float inputSourceWidth = 0.f, inputSourceHeight = 0.f;
    private boolean dimensionsFrozen = false;
    boolean commitedText = false;
    private int caretX,caretY,caretHeight,imeSelection=1;
    private boolean monitorCaret, firstDesktopKeyPending;
    private final Runnable replayDesktopCaret=this::reportCurrentDesktopCaret;
    private boolean desktopCaretReady() {
        return caretHeight>0 && hasWindowFocus() && isFocused() &&
                inputViewport.width()>0 && inputViewport.height()>0 &&
                inputSourceWidth>0 && inputSourceHeight>0;
    }
    private void reportCurrentDesktopCaret() {
        if (desktopCaretReady() && mIMM.isActive(this)) reportCaret();
    }
    private void desktopEditorChanged() {
        firstDesktopKeyPending=true;
        removeCallbacks(replayDesktopCaret);
        if (caretHeight>0) post(replayDesktopCaret);
    }
    public void setDesktopCaret(int x,int y,int height) {
        if (caretHeight==0 && height>0 && getDisplay()!=null)
            android.util.Log.i("Xdesx","Linux insertion marker available on display "+getDisplay().getDisplayId());
        if (caretHeight==0 && height>0) firstDesktopKeyPending=true;
        caretX=x; caretY=y; caretHeight=height;
        if (height>0) reportCurrentDesktopCaret();
        else if (monitorCaret && hasWindowFocus()) reportCaret();
    }
    private void reportCaret() {
        CursorAnchorInfo.Builder b=new CursorAnchorInfo.Builder()
                .setComposingText(-1,null).setSelectionRange(imeSelection,imeSelection);
        Matrix sourceToView=new Matrix();
        if (caretHeight>0 && inputViewport.width()>0 && inputViewport.height()>0 &&
                inputSourceWidth>0 && inputSourceHeight>0 && inputTransform.invert(sourceToView)) {
            int[] offset=new int[2];
            getLocationOnScreen(offset);
            sourceToView.postTranslate(offset[0],offset[1]);
            b.setMatrix(sourceToView);
            b.setInsertionMarkerLocation(caretX,caretY,caretY+caretHeight,caretY+caretHeight,
                    CursorAnchorInfo.FLAG_HAS_VISIBLE_REGION);
        }
        mIMM.updateCursorAnchorInfo(this,b.build());
    }
    private final InputConnection mConnection = new BaseInputConnection(this, false) {
        private CharSequence currentComposingText = null;

        // We can not inspect X windows and get currently edited text
        // or even check if currently focused element in window is editable.
        @Override public Editable getEditable() {
            return null;
        }
        // Keeps track of nested begin/end batch edit to ensure this connection always has a
        // balanced impact on its associated TextView.
        // A negative value means that this connection has been finished by the InputMethodManager.
        private int mBatchEditNesting = 0;
        @Override
        public boolean beginBatchEdit() {
            synchronized (this) {
                if (mBatchEditNesting >= 0) {
                    mBatchEditNesting++;
                    if (mBatchEditNesting == 1) {
                        resetCursorPosition = false;
                        requestedPos = -1;
                    }
                    return true;
                }
            }
            return false;
        }

        @Override
        public boolean endBatchEdit() {
            synchronized (this) {
                if (mBatchEditNesting > 0) {
                    // When the connection is reset by the InputMethodManager and reportFinish
                    // is called, some endBatchEdit calls may still be asynchronously received from the
                    // IME. Do not take these into account, thus ensuring that this IC's final
                    // contribution to mTextView's nested batch edit count is zero.
                    mBatchEditNesting--;
                    if (mBatchEditNesting == 0) {
                        sendCursorPosition();
                        requestedPos = -1;
                    }
                    return mBatchEditNesting > 0;
                }
            }
            return false;
        }

        // Needed to trace current fake cursor position.
        int currentPos = 1, requestedPos;
        boolean resetCursorPosition;
        void sendCursorPosition() {
            if (resetCursorPosition) {
                mIMM.updateSelection(LorieView.this, -1, -1, -1, -1);
                currentPos = 1;
            }
            imeSelection=currentPos;
            mIMM.updateSelection(LorieView.this, currentPos, currentPos, -1, -1);
        }

        // Needed to send arrow keys with IME's cursor control feature
        // Also gboard's word suggestions behave weird if there is no whitespace before cursor
        // and it always tries to remove whitespace after word so we put there ASCII letter.
        // Gboard stops suggesting words if it sees period after cursor.
        // Also in the case of whitespace it tries to remove it with `deleteSurroundingText`
        // so we can not use it here.
        @Override public CharSequence getTextBeforeCursor(int length, int flags) { return " "; }
        @Override public CharSequence getTextAfterCursor(int length, int flags) { return " "; }
        @Override public boolean setComposingRegion(int start, int end) { return true; }

        @Override
        public SurroundingText getSurroundingText(int beforeLength, int afterLength, int flags) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
                return new SurroundingText(beforeLength == 0 || afterLength == 0 ? " " : "  ", 1, 1, -1);
            else
                return null;
        }

        void sendKey(int k) {
            LorieView.this.sendKeyEvent(0, k, true);
            LorieView.this.sendKeyEvent(0, k, false);
        }

        void sendKeysWithoutCtrlAlt(Runnable keys) {
            if (activity.mExtraKeys != null)
                activity.mExtraKeys.withoutCtrlAlt(keys);
            else
                keys.run();
        }

        @Override public boolean deleteSurroundingText(int beforeLength, int afterLength) {
            if (requestedPos != -1 && requestedPos > currentPos && beforeLength > 0) {
                // sometimes gboard sees following whitespace and wants to remove it.
                // but we do not want to send backspace key events
                // because the whitespace is fake, it is required for cursor control
                requestedPos -= beforeLength;
                return true;
            }

            if (beforeLength == 1 && mBatchEditNesting > 0) {
                // in the case if this code was called between beginBatchEdit and endBatchEdit
                // most likely it was triggered by backspace key.
                // In the case of physical backspace we should cancel pending physical release
                keyReleaseHandler.removeMessages(KeyEvent.KEYCODE_DEL);
            }

            keyboardCtrl.without(() -> sendKeysWithoutCtrlAlt(() -> {
                for (int i=0; i<beforeLength; i++)
                    sendKey(KeyEvent.KEYCODE_DEL);
                for (int i=0; i<afterLength; i++)
                    sendKey(KeyEvent.KEYCODE_FORWARD_DEL);
            }));

            currentPos -= beforeLength;
            if (currentPos <= 1)
                resetCursorPosition = true;

            return true;
        }

        @Override public boolean deleteSurroundingTextInCodePoints(int beforeLength, int afterLength) {
            return deleteSurroundingText(beforeLength, afterLength);
        }

        /**
         * X server itself does not provide any way to compose text.
         * But we can simply send text we want and erase it in the case if user does not need it.
         *
         * @noinspection SameReturnValue*/
        boolean replaceText(CharSequence newText, boolean reuse) {
            keyboardCtrl.without(() -> typeText(newText));
            currentComposingText = reuse ? newText : null;

            if (activity.useTermuxEKBarBehaviour && activity.mExtraKeys != null)
                activity.mExtraKeys.unsetSpecialKeys();
            commitedText = true;
            return true;
        }

        private void typeText(CharSequence newText) {
            int oldLen = currentComposingText != null ? currentComposingText.length() : 0;
            int newLen = newText != null ? newText.length() : 0;
            if (oldLen > 0 && newLen > 0 && (currentComposingText.toString().startsWith(newText.toString())
                    || newText.toString().startsWith(currentComposingText.toString()))) {
                for (int i=0; i < oldLen - newLen; i++)
                    sendKey(KeyEvent.KEYCODE_DEL);
                if (newLen > oldLen)
                    sendTextEvent(newText.subSequence(oldLen, newLen).toString().getBytes(UTF_8));
            } else {
                for (int i = 0; i < oldLen; i++)
                    sendKey(KeyEvent.KEYCODE_DEL);
                if (newText != null)
                    sendTextEvent(newText.toString().getBytes(UTF_8));
            }
        }

        public boolean setSelection(int start, int end) {
            // Samsung keyboard moves cursor by sending DPAD directional key events.
            // Gboard invokes `setSelection`. We should handle both ways.
            if (mBatchEditNesting == 0) { // outside of batchedit so most likely cursor control
                if (start == end) {
                    if (start < 1)
                        sendKeysWithoutCtrlAlt(() -> sendKey(KeyEvent.KEYCODE_DPAD_LEFT));
                    else if (start > 1)
                        sendKeysWithoutCtrlAlt(() -> sendKey(KeyEvent.KEYCODE_DPAD_RIGHT));
                }

                mIMM.updateSelection(LorieView.this, -1, -1, -1, -1);
                mIMM.updateSelection(LorieView.this, 1, 1, -1, -1);
                currentPos = 1;
            } else if (mBatchEditNesting > 0){
                // Most likely gboard following whitespace and wants to remove it
                if (start == end && start > currentPos)
                    requestedPos = start;
            }
            return true;
        }

        @Override public boolean setComposingText(CharSequence text, int newCursorPosition) {
            return replaceText(text, true);
        }

        @Override
        public boolean commitText(CharSequence text, int newPos) {
            if (newPos > 0)
                currentPos = Math.max(1, newPos - 1 + currentPos + text.length());
            else
                resetCursorPosition = true;
            if (mBatchEditNesting == 0)
                // beginBatchEdit was not called so it will not be reported otherwise
                sendCursorPosition();

            return replaceText(text, false);
        }

        @Override
        public boolean finishComposingText() {
            // We do not implement real composing, so no need to finish it.
            currentComposingText = null;
            return true;
        }

        @Override
        public boolean sendKeyEvent(KeyEvent event) {
            return LorieView.this.dispatchKeyEvent(event);
        }

        @Override
        public boolean requestCursorUpdates(int cursorUpdateMode) {
            imeSelection=currentPos;
            monitorCaret=(cursorUpdateMode & InputConnection.CURSOR_UPDATE_MONITOR)!=0;
            if (monitorCaret || (cursorUpdateMode & InputConnection.CURSOR_UPDATE_IMMEDIATE)!=0) reportCaret();
            return true;
        }

        @Override
        public boolean requestCursorUpdates(int cursorUpdateMode, int cursorUpdateFilter) {
            return requestCursorUpdates(cursorUpdateMode);
        }
    };
    private final SurfaceHolder.Callback mSurfaceCallback = new SurfaceHolder.Callback() {
        @Override public void surfaceCreated(@NonNull SurfaceHolder holder) {}

        @Override public void surfaceChanged(@NonNull SurfaceHolder holder, int f, int width, int height) {
            voteRate();
            present(holder.getSurface(), true);
            width = getMeasuredWidth();
            height = getMeasuredHeight();

            Log.d("SurfaceChangedListener", "Surface was changed: " + width + "x" + height);
            updateViewport();
        }

        @Override public void surfaceDestroyed(@NonNull SurfaceHolder holder) {
            present(null, true);
        }
    };

    // xdesx phone: this view sits on a virtual display nobody looks at, and its picture goes straight into the phone
    // UI's SurfaceView instead. SurfaceFlinger then has no virtual display to composite every frame.
    private static Surface phoneOutput;
    private static int phoneOutputDisplay = Display.INVALID_DISPLAY, phoneOutputHint, phoneOutputSerial;
    private Surface presented;
    private static int phoneOutputWidth, phoneOutputHeight;
    private volatile int presentedSerial;
    private int inputSerial;
    private Runnable cancelProbe, cancelLive;
    private long liveSerial;
    private int liveWidth, liveHeight;
    private boolean liveEligible;
    private final Runnable liveReady = () -> {
        if (cancelLive == null && canPresentLayers()) layerCommand(XWindows.OUTPUT_READY);
    };

    private void layerCommand(int command) {
        ICmdEntryInterface server = activity.service;
        if (server == null || server != MainActivity.verifiedServer ||
                activity != MainActivity.getInstance("") || mNativeContext == 0 ||
                !connected() || !activity.getIntent().getBooleanExtra("xdesx_quiet", false)) return;
        try {
            server.windowCommand(0, command);
        } catch (android.os.RemoteException | RuntimeException e) {
            Log.w("LorieView", "Desktop output changed during layer request", e);
        }
    }

    // Input, layer placement and pointer must agree on one full desktop.
    // Panning a zoomed or occluded root still uses the single XRender picture.
    private boolean canPresentLayers() {
        return hiddenFramerate == 0 && presented != null && presented.isValid() && mNativeContext != 0 &&
                rendererZoom == 100 && obscuredBottom == 0 && !dimensionsFrozen &&
                !availableRect.isEmpty() && !viewport.isEmpty() && p.x > 0 && p.y > 0 &&
                inputViewport.equals(viewport) && inputSourceLeft == 0 && inputSourceTop == 0 &&
                inputSourceWidth == p.x && inputSourceHeight == p.y;
    }

    // Coalesce one change of Surface/geometry. Do not retry on frames,
    // unsuccessful binds, or the end of an ordinary layer lease.
    private void layerOutputChanged(boolean replaced) {
        boolean eligible = canPresentLayers();
        if (!replaced && eligible == liveEligible) return;
        liveEligible = eligible;
        MainActivity.handler.removeCallbacks(liveReady);
        if (eligible && cancelLive == null && activity.getIntent().getBooleanExtra("xdesx_quiet", false))
            MainActivity.handler.postDelayed(liveReady, 260);
    }

    private final android.content.ComponentCallbacks2 layerMemory = new android.content.ComponentCallbacks2() {
        @Override public void onConfigurationChanged(android.content.res.Configuration config) { }
        @Override public void onLowMemory() {
            MainActivity.handler.removeCallbacks(liveReady);
            layerCommand(XWindows.TRIM_LAYERS);
        }
        @Override public void onTrimMemory(int level) {
            // UI_HIDDEN alone need not mean pressure on an external display.
            if (level >= TRIM_MEMORY_BACKGROUND ||
                    (level >= TRIM_MEMORY_RUNNING_LOW && level < TRIM_MEMORY_UI_HIDDEN))
                onLowMemory();
        }
    };

    // Live window and pointer layers share this exact rectangle. In particular,
    // a CVT-rounded mode may leave a few columns on either side of the phone.
    Rect liveViewport() {
        return new Rect(viewport);
    }

    Surface bindLive(Runnable cancel, boolean motion, boolean trace) {
        if (!canPresentLayers() || cancelLive != null || cancelProbe != null || cancel == null) return null;
        if (!setLiveCursor(mNativeContext, ++liveSerial, motion, trace)) return null;
        cancelLive = cancel;
        MainActivity.handler.removeCallbacks(liveReady);
        liveWidth = p.x;
        liveHeight = p.y;
        return presented;
    }

    void unbindLive(Runnable cancel) {
        if (cancel == null || cancelLive != cancel) return;
        cancelLive = null;
        setLiveCursor(mNativeContext, 0, false, false);
    }

    private void stopLive() {
        Runnable stop = cancelLive;
        if (stop != null) {
            unbindLive(stop);
            stop.run();
        }
    }

    // Reported from the renderer. A late failure cannot cancel a later lease.
    @Keep
    private void liveCursorFailed(long serial) {
        MainActivity.handler.post(() -> {
            if (liveSerial == serial) stopLive();
        });
    }

    // Main thread only. The output can be a phone Surface owned by a different view.
    Surface bindProbe(Runnable cancel) {
        if (presented == null || !presented.isValid() || cancelProbe != null || cancelLive != null) return null;
        cancelProbe = cancel;
        return presented;
    }

    void unbindProbe(Runnable cancel) {
        if (cancelProbe == cancel) cancelProbe = null;
    }

    private void stopProbe() {
        if (cancelProbe != null) cancelProbe.run();
        cancelProbe = null;
    }

    static boolean usesPhoneOutput(Display display) {
        return phoneOutput != null && display != null && display.getDisplayId() == phoneOutputDisplay;
    }

    boolean matchesPhoneSurface(int width, int height) {
        return mNativeContext != 0 && presented == phoneOutput && presentedSerial == phoneOutputSerial &&
                inputSerial == presentedSerial &&
                width == phoneOutputWidth && height == phoneOutputHeight;
    }

    public static void clearPhoneOutput() {
        setPhoneOutput(null, 0, Display.INVALID_DISPLAY, 0, 0);
    }

    /** The view on display {@code displayId} draws into {@code surface}, whose buffer transform hint is {@code hint},
     *  instead of its own surface; null puts every view back on its own. Publish again whenever the surface changes.
     *  When this returns no renderer draws into the previous surface any more. */
    public static void setPhoneOutput(Surface surface, int hint, int displayId, int width, int height) {
        // Use the physical holder's logical frame before any buffer rotation.
        phoneOutputWidth = width;
        phoneOutputHeight = height;
        phoneOutput = surface;
        phoneOutputHint = hint;
        phoneOutputDisplay = surface == null ? Display.INVALID_DISPLAY : displayId;
        phoneOutputSerial++;
        for (MainActivity a : MainActivity.getInstances()) {
            LorieView v = a.getLorieView();
            if (v != null) v.present(v.ownSurface(), false);
        }
    }

    private Surface ownSurface() {
        Surface s = getHolder().getSurface();
        return s != null && s.isValid() ? s : null;
    }

    /** Hands the renderer the phone's surface while this view is on its display, else {@code own}. ownChanged: own
     *  was just created or resized, the renderer takes it again as it always did. */
    private void present(Surface own, boolean ownChanged) {
        Display d = getDisplay();
        boolean phone = usesPhoneOutput(d);
        Surface target = phone ? phoneOutput : own;
        // xdesx's viewer never belongs on the phone's own display (the phone desktop is its virtual display): there it
        // is only passing through, after an unplug, until xdesx moves it. Drawing into its own surface there showed the
        // HDMI-sized picture askew over the whole phone for ~0.75 s. Same for a display that was just removed.
        if (!phone && d != null && (d.getDisplayId() == Display.DEFAULT_DISPLAY || !d.isValid())
                && activity.getIntent().getBooleanExtra("xdesx_quiet", false))
            target = null;
        int serial = phone ? phoneOutputSerial : 0;
        if (target == presented && serial == presentedSerial && (phone || !ownChanged))
            return;
        stopLive();
        stopProbe();
        presented = target;
        surfaceChanged(mNativeContext, target, phone ? phoneOutputHint : 0);
        presentedSerial = serial;
        // A new native window clears expectedW/H. Its holder can be the only
        // one to resize on resume, so don't wait for the virtual view to lay out.
        if (target != null && !ownChanged && mNativeContext != 0 && activity.prefs != null)
            updateViewport();
        layerOutputChanged(true);
    }

    @Override
    protected void onConfigurationChanged(android.content.res.Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        present(ownSurface(), false); // a move to another display arrives here
    }

    /** Ask for the display's fastest refresh rate at its resolution, or the desktop's frame rate limit when the
     *  desktop on desktopDisplay is capped (desktopRate): a 60 limit lets a 120 Hz panel drop to 60 Hz. Without a vote
     *  MIUI keeps an app at 60 Hz on a 120 Hz phone. SurfaceFlinger counts the vote only while the layer posts frames,
     *  so an idle desktop does not hold the panel at 120 Hz. Seamless changes only: a full mode set would blank the
     *  screen. */
    public static void preferDesktopRate(Surface surface, Display display, int desktopDisplay) {
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.S
            || surface == null || !surface.isValid() || display == null) return;
        try {
            surface.setFrameRate(desktopRate(display, desktopDisplay), Surface.FRAME_RATE_COMPATIBILITY_DEFAULT, Surface.CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS);
        } catch (RuntimeException e) {
            Log.w("LorieView", "no refresh rate vote", e);
        }
    }

    /** The fastest rate the display reaches seamlessly at its resolution: what preferDesktopRate asks for without a limit. */
    public static float fastestRate(Display display) {
        Display.Mode now = display.getMode();
        float fastest = now.getRefreshRate();
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.S)
            for (float r : now.getAlternativeRefreshRates()) fastest = Math.max(fastest, r);
        return fastest;
    }

    public LorieView(Context context, AttributeSet attrs) { super(context, attrs); }

    {
        getHolder().addCallback(mSurfaceCallback);
        clipboard = (ClipboardManager) getContext().getSystemService(Context.CLIPBOARD_SERVICE);
        mNativeContext = nativeInit();

        setFocusable(true);
        setFocusableInTouchMode(true);

        // No background, not even a transparent one: a view that draws is kept out of the window's transparent region,
        // and SurfaceFlinger then blends this whole window over the desktop on every frame.
        setDefaultFocusHighlightEnabled(false);
    }

    /** Movable buttons are translated without a layout, so this region would go stale and cut them off. */
    @Override public boolean gatherTransparentRegion(android.graphics.Region region) {
        if (region == null || activity == null || !activity.overlaysPicture())
            return super.gatherTransparentRegion(region);
        region.setEmpty();
        return true;
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        // A view attached again after onDetachedFromWindow gets a new native side, or it stays dead
        if (mNativeContext == 0)
            mNativeContext = nativeInit();
        getContext().getApplicationContext().registerComponentCallbacks(layerMemory);
    }

    @Override
    protected void onDetachedFromWindow() {
        stopLive();
        stopProbe();
        getContext().getApplicationContext().unregisterComponentCallbacks(layerMemory);
        MainActivity.handler.removeCallbacks(liveReady);
        liveEligible = false;
        removeCallbacks(replayDesktopCaret);
        super.onDetachedFromWindow();
        nativeDestroy(mNativeContext);
        mNativeContext = 0;
        presented = null; // the next native side has been given nothing yet
    }

    public void setCallback(Callback callback) {
        mCallback = callback;
        triggerCallback();
    }

    public void triggerCallback() {
        requestFocus();
        updateViewport();
    }

    /** Shows or hides the soft keyboard for this view, the same way focusing an editable field would. */
    public void setKeyboardVisible(boolean visible) {
        if (visible) {
            requestFocus();
            mIMM.showSoftInput(this, 0);
        } else
            mIMM.hideSoftInputFromWindow(getWindowToken(), 0);
    }

    public void toggleKeyboardVisible() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsets insets = getRootWindowInsets();
            setKeyboardVisible(insets == null || !insets.isVisible(WindowInsets.Type.ime()));
        } else {
            requestFocus();
            mIMM.toggleSoftInput(InputMethodManager.SHOW_FORCED, 0);
        }
    }

    // Zero when the desktop must preserve a fullscreen window's aspect ratio.
    static java.util.function.IntSupplier phoneDesktopRender = () -> 0;

    /** Set the X mode and report whether it was sized for this phone surface before CVT alignment. */
    private boolean getDimensionsFromSettings(int width, int height, boolean phone) {
        Prefs prefs = activity.prefs;
        int w = width;
        int h = height;
        boolean fill = false;
        switch(prefs.displayResolutionMode.get()) {
            case "scaled": {
                int scale = prefs.displayScale.get();
                w = width * 100 / scale;
                h = height * 100 / scale;
                break;
            }
            case "exact": {
                String[] resolution = prefs.displayResolutionExact.get().split("x");
                w = Integer.parseInt(resolution[0]);
                h = Integer.parseInt(resolution[1]);
                break;
            }
            case "custom": {
                try {
                    String[] resolution = prefs.displayResolutionCustom.get().split("x");
                    w = Integer.parseInt(resolution[0]);
                    h = Integer.parseInt(resolution[1]);
                    if (w <= 0 || h <= 0)
                        throw new NumberFormatException();
                    if (phone) {
                        int render = phoneDesktopRender.getAsInt();
                        fill = render > 0 && w == Math.round(width * render / 100f)
                                && h == Math.round(height * render / 100f);
                    }
                } catch (NumberFormatException | PatternSyntaxException ignored) {
                    w = 1280;
                    h = 1024;
                }
                break;
            }
        }

        if (prefs.adjustResolution.get() && ((width < height && w > h) || (width > height && w < h))) {
            setCvtDimensions(h, w);
            return false;
        }
        setCvtDimensions(w, h);
        return fill;
    }

    // The X screen ends up slightly smaller than requested, libxcvt rounds the mode width down.
    private void setCvtDimensions(int width, int height) {
        int granularity = 8; // horizontal granularity of a cvt mode
        int rounded = Math.max(granularity, width - width % granularity);
        // 1366 is not a multiple of it, and libxcvt makes an exception for exactly this size.
        p.set(rounded == 1360 && height == 768 ? 1366 : rounded, height);
    }

    private void updateInputTransform() {
        inputTransform.reset();
        if (inputViewport.width()>0 && inputViewport.height()>0) {
            inputTransform.postTranslate(-inputViewport.left, -inputViewport.top);
            inputTransform.postScale(inputSourceWidth / inputViewport.width(), inputSourceHeight / inputViewport.height());
            inputTransform.postTranslate(inputSourceLeft, inputSourceTop);
        }
        if (caretHeight>0) reportCurrentDesktopCaret();
        if (mCallback != null)
            mCallback.inputTransformChanged(p.x, p.y, new Matrix(inputTransform));
    }

    /** Map a point from this view to the visible part of X using the renderer's current input transform. */
    public boolean mapViewPointToDesktop(float[] point) {
        if (inputSourceWidth <= 0 || inputSourceHeight <= 0 || p.x < 1 || p.y < 1 ||
                point[0] < inputViewport.left || point[0] >= inputViewport.right ||
                point[1] < inputViewport.top || point[1] >= inputViewport.bottom) return false;
        inputTransform.mapPoints(point);
        point[0] = Math.max(0, Math.min(p.x-1,point[0]));
        point[1] = Math.max(0, Math.min(p.y-1,point[1]));
        return true;
    }

    private static volatile int cappedDisplay = Display.INVALID_DISPLAY;
    private static volatile int cappedFramerate;

    /** The X desktop runs at no more than framerate (0: no limit) on that display, whatever the display says.
     *  INVALID_DISPLAY for none. Applies at once: the X server paces Present and vblank by the rate it is sent. */
    public static void capFramerate(int displayId, int framerate) {
        if (displayId == cappedDisplay && framerate == cappedFramerate) return;
        cappedFramerate = framerate;
        cappedDisplay = displayId;
        for (MainActivity a : MainActivity.getInstances()) {
            LorieView v = a.getLorieView();
            if (v == null) continue;
            v.voteRate();
            if (v.p.x > 0 && v.p.y > 0) v.sendWindowChange();
        }
    }

    private void voteRate() {
        Display d = getDisplay();
        if (d != null) preferDesktopRate(ownSurface(), d, d.getDisplayId());
    }

    private static volatile int hiddenFramerate;

    /** While nobody sees the desktop (xdesx in the background, screen off): every X client, vsynced or not, runs at no
     *  more than framerate. Programs keep running (audio, downloads, timers); only drawing slows. 0 lifts it. */
    public static void hideDesktop(int framerate) {
        if (framerate == hiddenFramerate) return;
        hiddenFramerate = framerate;
        for (MainActivity a : MainActivity.getInstances()) {
            LorieView v = a.getLorieView();
            if (v == null) continue;
            if (framerate > 0) v.stopLive();
            if (v.p.x > 0 && v.p.y > 0) v.sendWindowChange();
            v.layerOutputChanged(true);
        }
    }

    /** fastestRate, held to the limit when the X desktop on displayId is capped (capFramerate). */
    public static float desktopRate(Display display, int displayId) {
        float rate = fastestRate(display);
        int cap = cappedFramerate;
        return displayId == cappedDisplay && cap > 0 ? Math.min(rate, cap) : rate;
    }

    /**
     * Which Android displays are screens of their own, as the app decides it: TargetDisplay.isReal in xdesx, set once
     * at start (XdesxApp). This module has no TargetDisplay, and guessing here is what named the phone's own screen
     * "external": the phone shows the desktop in a virtual display of its own (setPhoneOutput below), which is neither
     * the built-in display nor a monitor.
     */
    public static java.util.function.Predicate<Display> realDisplay = d -> false;

    /** The name of the X output: the kind of display the desktop is drawn on, which is also what the server publishes
     *  as _XDESX_TARGET_DISPLAY for the desktop's own checks (linux/check/display-check.sh j). Android is the only side
     *  that knows - the X server has one output whichever display hosts it. */
    private String outputName(Display d) {
        if (d == null || d.getDisplayId() == Display.DEFAULT_DISPLAY) return "builtin";
        // Samsung DeX presents the app on an external display, whichever kind of display Android reports for it
        return SamsungDexUtils.checkDeXEnabled(activity) || realDisplay.test(d) ? "external" : "builtin";
    }

    private void sendWindowChange() {
        // The rate the surface asked for, not the current one: when this runs the panel may still be at 60 Hz before the
        // vote takes effect, and the X server would then pace itself at 60 for good. Its ticks follow the real screen.
        Display d = getDisplay();
        int framerate = (int) (d != null ? desktopRate(d, d.getDisplayId()) : 30);
        // The limit in force (that rate when a limit holds this desktop, else 0): the X server publishes it as
        // _XDESX_FRAME_CAP for xdesx's Vulkan WSI layer, which holds the apps that do not wait for vblank
        int frameCap = d != null && d.getDisplayId() == cappedDisplay && cappedFramerate > 0 ? framerate : 0;
        int hidden = hiddenFramerate;
        if (hidden > 0 && hidden < framerate) framerate = frameCap = hidden;

        // xdesx: the X screen's DPI goes along with its size (DISPLAY.md §4.1); 0 keeps what the X server has
        int dpi = activity.prefs != null ? activity.prefs.xdesxDpi.get() : 0;
        sendWindowChange(mNativeContext, p.x, p.y, framerate, frameCap, dpi, outputName(d));
    }

    @Keep
    @SuppressWarnings("unused")
    private void setRendererViewport(int viewportLeft, int viewportTop, int viewportWidth, int viewportHeight,
                                            float sourceLeft, float sourceTop, float sourceWidth, float sourceHeight) {
        int serial = presentedSerial;
        MainActivity.handler.post(() -> {
            // A report still queued from the previous output must not undo the new touch map.
            if (mNativeContext == 0 || serial != presentedSerial) return;
            // A queued report from the previous geometry must not retarget
            // input while an independent stack has the newer lease.
            if (cancelLive != null && (viewportLeft != viewport.left || viewportTop != viewport.top ||
                    viewportWidth != viewport.width() || viewportHeight != viewport.height() ||
                    sourceLeft != 0 || sourceTop != 0 || sourceWidth != p.x || sourceHeight != p.y)) return;
            inputSerial = serial;
            inputViewport.set(viewportLeft, viewportTop, viewportLeft + viewportWidth, viewportTop + viewportHeight);
            inputSourceLeft = sourceLeft;
            inputSourceTop = sourceTop;
            inputSourceWidth = sourceWidth;
            inputSourceHeight = sourceHeight;
            updateInputTransform();
            layerOutputChanged(false);
        });
    }

    /** Keeps the X screen size while the window is floating, the picture is scaled instead. */
    public void freezeDimensions(boolean freeze) {
        if (dimensionsFrozen == freeze || (freeze && (p.x == 0 || p.y == 0)))
            return;

        if (freeze) stopLive();
        dimensionsFrozen = freeze;
        layerOutputChanged(false);
        if (!freeze)
            requestLayout(); // measuring is what reapplies the dimensions, and the window may still be resizing
    }

    /** Aspect ratio of the X screen, null if its size is not known yet. */
    /** The X screen's size, zero until it is known. */
    public Point screenSize() {
        return new Point(p);
    }

    public Rational getScreenAspectRatio() {
        return p.x == 0 || p.y == 0 ? null : new Rational(p.x, p.y);
    }

    /** Height of the picture the soft keyboard covers instead of the picture being shrunk for it. */
    public void setObscuredBottom(int height) {
        if (obscuredBottom == height)
            return;

        if (height != 0) stopLive();
        obscuredBottom = height;
        updateViewport();
    }

    /** Drawable area, in this view's own local coordinates, with insets already excluded. */
    public Rect getAvailableRect() {
        return new Rect(availableRect);
    }

    public void setContentInsets(int left, int top, int right, int bottom) {
        if (contentInsets.left == left && contentInsets.top == top && contentInsets.right == right && contentInsets.bottom == bottom)
            return;

        contentInsets.set(left, top, right, bottom);
        updateViewport();
    }

    private void updateViewport() {
        Prefs prefs = activity.prefs;

        // The virtual display may retain its landscape layout after the phone
        // surface has rotated. Center the picture in the actual render target.
        boolean phone = usesPhoneOutput(getDisplay());
        int surfaceW = phone ? phoneOutputWidth : getMeasuredWidth();
        int surfaceH = phone ? phoneOutputHeight : getMeasuredHeight();
        // Views the insets reserve room for are hidden while the dimensions are frozen.
        Rect insets = dimensionsFrozen ? NO_INSETS : contentInsets;
        int availableLeft = insets.left, availableTop = insets.top;
        int availableW = Math.max(0, surfaceW - insets.left - insets.right);
        int availableH = Math.max(0, surfaceH - insets.top - insets.bottom);

        availableRect.set(availableLeft, availableTop, availableLeft + availableW, availableTop + availableH);

        if (availableW == 0 || availableH == 0) {
            stopLive();
            layerOutputChanged(false);
            return;
        }

        int previousWidth = p.x, previousHeight = p.y;
        boolean fillPhone = !dimensionsFrozen && getDimensionsFromSettings(availableW, availableH, phone);

        int drawW = availableW;
        int drawH = availableH;

        // A floating window is given the aspect ratio of the picture, stretching it there is pointless.
        if (!fillPhone && (dimensionsFrozen || !prefs.displayStretch.get())) {
            if (drawW > drawH * p.x / p.y)
                drawW = drawH * p.x / p.y;
            else
                drawH = drawW * p.y / p.x;
        }

        // The picture keeps its size when the soft keyboard covers the bottom, it is just centered
        // in what is left visible, and only what still does not fit there is left to be scrolled.
        int visibleH = Math.max(0, availableH - obscuredBottom);
        int left = availableLeft + (availableW - drawW) / 2;
        int top = availableTop + Math.max(0, (visibleH - drawH) / 2);

        boolean resized = left != viewport.left || top != viewport.top ||
                drawW != viewport.width() || drawH != viewport.height() ||
                previousWidth != p.x || previousHeight != p.y;
        if (cancelLive != null && (resized || liveWidth != p.x || liveHeight != p.y))
            stopLive();
        viewport.set(left, top, left + drawW, top + drawH);
        int hiddenBottom = Math.max(0, viewport.bottom - (availableTop + visibleH));
        // With zoom or the IME cropping the picture only the renderer knows the
        // new source rectangle. Don't accept taps against the previous output.
        boolean fullSource = rendererZoom == 100 && hiddenBottom == 0;
        if (fullSource) inputSerial = presentedSerial;
        if (fullSource || inputSourceWidth == 0.f || inputSourceHeight == 0.f) {
            inputViewport.set(viewport);
            inputSourceLeft = inputSourceTop = 0.f;
            inputSourceWidth = p.x;
            inputSourceHeight = p.y;
        }
        setViewport(mNativeContext, viewport.left, viewport.top, viewport.width(), viewport.height(), p.x, p.y, hiddenBottom);

        updateInputTransform();
        if (!dimensionsFrozen)
            sendWindowChange();
        layerOutputChanged(resized);
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        super.onMeasure(widthMeasureSpec, heightMeasureSpec);
        updateViewport();
    }

    @Override
    public void sendMouseWheelEvent(float deltaX, float deltaY) {
        sendMouseEvent(deltaX, deltaY, BUTTON_SCROLL, false, true);
    }

    static final Set<Integer> imeBuggyKeys = Set.of(
            KeyEvent.KEYCODE_DEL,
            KeyEvent.KEYCODE_CTRL_LEFT,
            KeyEvent.KEYCODE_CTRL_RIGHT,
            KeyEvent.KEYCODE_SHIFT_LEFT,
            KeyEvent.KEYCODE_SHIFT_RIGHT
    );

    Handler keyReleaseHandler = new Handler(Looper.getMainLooper()) {
        @Override public void handleMessage(Message msg) {
            if (msg.what != 0)
                sendKeyEvent(0, msg.what, false);
        }
    };

    @Override
    public boolean dispatchKeyEventPreIme(KeyEvent event) {
        // A served editor and its IME session can become ready after focus and the
        // first geometry update. Replay before the key that starts composition.
        if (firstDesktopKeyPending && event.getAction()==KeyEvent.ACTION_DOWN &&
                desktopCaretReady() && mIMM.isActive(this)) {
            firstDesktopKeyPending=false;
            reportCaret();
        }
        // Game passthrough: a held key must reach X as held. An IME (Fcitx5 with a physical keyboard) turns a letter
        // into committed text, so a held W arrived as a tap per key repeat and the player moved one step.
        if (activity.linuxGameCapture())
            return activity.handleKey(event);
        if (activity.getIntent().getBooleanExtra("xdesx_quiet",false))
            return false; // The associated Android IME gets the first chance to compose Linux text.
        if (imeBuggyKeys.contains(event.getKeyCode())) {
            // IME does not handle/send events for some keys correctly correctly.
            // So we should send key release manually in the case if IME will not send it...
            // I.e. in the case of CTRL+Backspace IME does not send Backspace release event.
            int action = event.getAction();
            if (action == KeyEvent.ACTION_UP)
                keyReleaseHandler.sendEmptyMessageDelayed(event.getKeyCode(), 50);
        }

        if (hardwareKbdScancodesWorkaround)
            return false;

        return activity.handleKey(event);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (imeBuggyKeys.contains(event.getKeyCode())) {
            // remove messages we posted in dispatchKeyEventPreIme
            int action = event.getAction();
            if (action == KeyEvent.ACTION_UP)
                keyReleaseHandler.removeMessages(event.getKeyCode());
        }

        return super.dispatchKeyEvent(event);
    }

    ClipboardManager.OnPrimaryClipChangedListener clipboardListener = this::handleClipboardChange;

    public void reloadPreferences(Prefs p) {
        String filtering = p.displayFilteringMode.get();
        // 1 and 2 are the renderer's own upscalers (Catmull-Rom, FSR EASU), which sample linearly
        setFiltering(mNativeContext, "nearest".equals(filtering) ? GLES20.GL_NEAREST : "sharp".equals(filtering) ? 1
                : "fsr".equals(filtering) ? 2 : GLES20.GL_LINEAR);
        setFollowCursorPan(mNativeContext, p.zoomFollowsCursor.get());
        hardwareKbdScancodesWorkaround = p.hardwareKbdScancodesWorkaround.get();
        clipboardSyncEnabled = p.clipboardEnable.get();
        setClipboardSyncEnabled(mNativeContext, clipboardSyncEnabled, clipboardSyncEnabled);
        activity.mInputHandler.refreshInputDevices();
    }

    // It is used in native code
    /** X copied this (it is on the phone's clipboard already): for the other devices xdesx joins (ShareHub). */
    public static volatile java.util.function.Consumer<String> onClipboardFromX;

    void setClipboardText(String text) {
        try {
            clipboard.setPrimaryClip(ClipData.newPlainText("X11 clipboard", text));
        } catch (RuntimeException e) {
            // A copy over Binder's ~1 MB transaction limit (TransactionTooLargeException) stays an X copy: the X
            // server keeps serving it to X clients, only Android's clipboard does not get it.
            android.util.Log.w("LorieView", "clipboard: " + text.length() + " chars stay on the X side: " + e);
            return;
        }
        java.util.function.Consumer<String> share = onClipboardFromX;
        if (share != null) share.accept(text);

        // Android does not send PrimaryClipChanged event to the window which posted event
        // But in the case we are owning focus and clipboard is unchanged it will be replaced by the same value on X server side.
        // Not cool in the case if user installed some clipboard manager, clipboard content will be doubled.
        lastClipboardTimestamp = System.currentTimeMillis() + 150;
    }

    private volatile String computerClipboard;

    /** Text copied on a computer, to be what X pastes. Android's clipboard already has it, but cannot be read without the focus. */
    public void setComputerClipboard(String text) {
        computerClipboard = text;
        if (clipboardSyncEnabled) sendClipboardAnnounce(mNativeContext, MIME_TEXT);
    }

    /* What a clipboard carries, as lorie.h has it: the X server serves text as UTF8_STRING/STRING and an image as
     * image/png. */
    private static final int MIME_TEXT = 0, MIME_PNG = 1;
    /* An image is read whole before it goes over the socket; the server and the app both stop at 64 MB. */
    private static final int MAX_IMAGE = 64 << 20;
    /* A decoded image is pixels in memory (4 bytes each) before it is a PNG: more than the PNG it is to become is not
     * worth decoding to find that out. Past this budget an image is sampled down until it fits; one that does not fit
     * even sampled (or whose PNG stays over the cap) is refused, and X hears an empty copy. */
    private static final long MAX_PIXELS = MAX_IMAGE;

    /** A compressed image is being read; one at a time: a burst of pastes waits for the copy that is being read, which
     *  answers them all (the server hands one copy to every client that asked). */
    private boolean readingClipboardImage;
    private int clipboardRequest;

    /** Android hands an image over as a content URI, never as bytes: read the first one as PNG (a screenshot already
     *  is one). Runs on its own thread, see answerClipboardImage. */
    private byte[] clipboardPng(ClipData clip) {
        if (clip == null) return null;
        ContentResolver resolver = getContext().getContentResolver();

        for (int i = 0; i < clip.getItemCount(); i++) {
            Uri uri = clip.getItemAt(i).getUri();
            if (uri == null) continue;
            // The type of the item's own URI. A clip's description holds one entry per MIME type, not per item:
            // getMimeType(i) is indexed by type, and a clip of two items that carries one type threw
            // IndexOutOfBoundsException here - inside the answer an X client waits for, which then waited forever.
            try {
                String type = resolver.getType(uri);
                if (type == null || !type.startsWith("image/")) continue;
                byte[] png = "image/png".equals(type) ? pngAsIs(resolver, uri) : pngReencoded(resolver, uri);
                if (png != null) return png;
            } catch (IOException | SecurityException e) {
                Log.w("CLIP", "clipboard image unreadable: " + e.getClass().getSimpleName());
            }
        }
        return null;
    }

    /** A PNG item as it is, up to MAX_IMAGE. */
    private static byte[] pngAsIs(ContentResolver resolver, Uri uri) throws IOException {
        try (InputStream in = resolver.openInputStream(uri)) {
            return in == null ? null : readFully(in, MAX_IMAGE);
        }
    }

    /** Any other image (a photo is a JPEG) as a PNG: X clients are offered image/png only. Its size is read before it
     *  is decoded - a 8000x6000 photo is 190 MB of pixels - and over MAX_PIXELS it is decoded sampled down by the
     *  factor that fits (inSampleSize: w/n x h/n pixels). */
    private static byte[] pngReencoded(ContentResolver resolver, Uri uri) throws IOException {
        BitmapFactory.Options bounds = new BitmapFactory.Options();
        bounds.inJustDecodeBounds = true;
        try (InputStream in = resolver.openInputStream(uri)) {
            if (in == null) return null;
            BitmapFactory.decodeStream(in, null, bounds);   // null, and no pixels: only the size is wanted
        }
        if (bounds.outWidth < 1 || bounds.outHeight < 1) return null;

        int sample = 1;
        while ((long) (bounds.outWidth / sample) * (bounds.outHeight / sample) * 4 > MAX_PIXELS) sample *= 2;
        if (bounds.outWidth / sample < 1 || bounds.outHeight / sample < 1) return null;

        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inSampleSize = sample;
        Bitmap bitmap;
        try (InputStream in = resolver.openInputStream(uri)) {
            if (in == null) return null;
            bitmap = BitmapFactory.decodeStream(in, null, options);
        }
        if (bitmap == null) return null;
        // The cap is on what goes over the socket: a PNG of noise can be larger than the pixels it came from
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        try {
            return bitmap.compress(Bitmap.CompressFormat.PNG, 100, png) && png.size() <= MAX_IMAGE ? png.toByteArray() : null;
        } finally {
            bitmap.recycle();
        }
    }

    private static byte[] readFully(InputStream in, int limit) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[64 * 1024];
        for (int n; (n = in.read(buffer)) > 0; ) {
            if (out.size() + n > limit) return null;
            out.write(buffer, 0, n);
        }
        return out.size() > 0 ? out.toByteArray() : null;
    }

    /** Reads the phone's image and answers X with it, on its own thread: a photo is tens of megabytes of reading and
     *  re-encoding, which is seconds on the thread that draws, takes input and asked for this. */
    private void answerClipboardImage(int serial) {
        byte[] png = null;
        try {
            png = clipboardPng(clipboard.getPrimaryClip());
        } catch (RuntimeException e) {
            Log.w("CLIP", "clipboard image unreadable");
        }
        byte[] result = png;
        // Detach destroys the native context on the UI thread. Check and send on that same thread.
        keyReleaseHandler.post(() -> {
            readingClipboardImage = false;
            if (mNativeContext == 0) return;
            if (serial != clipboardRequest) {
                if (imageRequested) requestClipboard(clipboardRequest);
                return;
            }
            sendClipboardEvent(mNativeContext, result != null ? result : new byte[0],
                    result != null ? MIME_PNG : MIME_TEXT, serial);
        });
    }

    private boolean imageRequested;

    /** @noinspection unused*/ // It is used in native code
    void requestClipboard(int serial) {
        clipboardRequest = serial;
        imageRequested = false;
        try {
            readClipboard(serial);
        } catch (RuntimeException e) {
            Log.w("CLIP", "clipboard unavailable");
            sendClipboardEvent(mNativeContext, new byte[0], MIME_TEXT, serial);
        }
    }

    private void readClipboard(int serial) {
        ClipDescription desc = clipboardSyncEnabled ? clipboard.getPrimaryClipDescription() : null;
        boolean isText = desc != null && (desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN) || desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_HTML));
        if (!isText && desc != null && desc.hasMimeType("image/*")) {
            imageRequested = true;
            if (!readingClipboardImage) {
                readingClipboardImage = true;
                new Thread(() -> answerClipboardImage(serial), "xdesk-clipboard-image").start();
            }
            return;
        }
        CharSequence clip = isText ? clipboard.getText() : null;
        // Without the focus Android reads nothing here. What a computer just copied is known anyway
        String fromComputer = computerClipboard;
        if (fromComputer != null && clip != null && !fromComputer.contentEquals(clip)) fromComputer = computerClipboard = null;
        String text = fromComputer != null && clipboardSyncEnabled ? fromComputer : clip != null ? clip.toString() : "";

        // A requesting X11 client blocks on a SelectionNotify, so this must always answer, even
        // with an empty string, or the request is left unresolved.
        sendClipboardEvent(mNativeContext, text.getBytes(UTF_8), MIME_TEXT, serial);
        if (!text.isEmpty())
            Log.d("CLIP", "sending clipboard contents, " + text.length() + " characters");  // never the text: every device's copies come here
    }

    public void handleClipboardChange() {
        checkForClipboardChange();
    }

    public void checkForClipboardChange() {
        ClipDescription desc = clipboard.getPrimaryClipDescription();
        // Below API 26 the clipboard carries no timestamp, so every change looks like a new one.
        long timestamp = desc == null || Build.VERSION.SDK_INT < Build.VERSION_CODES.O ? lastClipboardTimestamp + 1 : desc.getTimestamp();
        boolean text = desc != null && (desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN) ||
                desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_HTML));   // what requestClipboard reads as text
        boolean image = desc != null && desc.hasMimeType("image/*");
        if (clipboardSyncEnabled && desc != null && lastClipboardTimestamp < timestamp && (text || image)) {
            lastClipboardTimestamp = timestamp;
            sendClipboardAnnounce(mNativeContext, text ? MIME_TEXT : MIME_PNG);
            Log.d("CLIP", "sending clipboard announce");
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);

        requestFocus();
        if (hasFocus) desktopEditorChanged();
        else {
            removeCallbacks(replayDesktopCaret);
            // Keys held now never get their release here, Android sends it with FLAG_CANCELED or not at all
            activity.mInputHandler.releaseKeys();
        }

        if (clipboardSyncEnabled && hasFocus) {
            clipboard.addPrimaryClipChangedListener(clipboardListener);
            checkForClipboardChange();
        } else
            clipboard.removePrimaryClipChangedListener(clipboardListener);

        activity.mInputHandler.refreshInputDevices();
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
        monitorCaret=false;
        desktopEditorChanged();
        if (activity.prefs.enforceCharBasedInput.get())
            outAttrs.inputType = InputType.TYPE_NULL;
        else
            outAttrs.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS | InputType.TYPE_TEXT_VARIATION_NORMAL;
        outAttrs.actionLabel = "↵";
        // Note that IME_ACTION_NONE cannot be used as that makes it impossible to input newlines using the on-screen
        // keyboard on Android TV (see https://github.com/termux/termux-app/issues/221).
        outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN;
        return mConnection;
    }

    /**
     * Unfortunately there is no direct way to focus inside X windows.
     * As a workaround we will reset IME on X window focus change and any user interaction
     * with LorieView except sending keys, text (Unicode) and mouse movements.
     * We must reset IME to get rid of pending composing, predictive text and other status related stuff.
     * It is called from native code, not from Java.
     * @noinspection unused
     */
    @Keep void resetIme() {
        if (!commitedText)
            return;

        postDelayed(() -> {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU)
                mIMM.invalidateInput(this);
            else
                mIMM.restartInput(this);
        }, 10);
    }

    @FastNative private native long nativeInit();
    // Not @FastNative: it joins the renderer thread and runs JNI code while tearing the view down
    private native void nativeDestroy(long ptr);
    /** transformHint: the surface's buffer transform hint (SurfaceControl.BUFFER_TRANSFORM_*), the renderer draws pre-rotated for it. */
    @FastNative private native void surfaceChanged(long ptr, Surface surface, int transformHint);
    private native boolean setLiveCursor(long ptr, long serial, boolean motion, boolean trace);
    @FastNative private native void setFiltering(long ptr, int filtering);
    @FastNative private native void setClipboardSyncEnabled(long ptr, boolean enabled, boolean ignored);
    @FastNative private native void sendClipboardAnnounce(long ptr, int mime);
    @FastNative private native void sendClipboardEvent(long ptr, byte[] data, int mime, int serial);
    @FastNative private native void sendWindowChange(long ptr, int width, int height, int framerate, int frameCap, int dpi, String name);
    @FastNative private native void setViewport(long ptr, int x, int y, int width, int height, int expectedWidth, int expectedHeight, int hiddenBottom);
    @FastNative private native void setRendererZoom(long ptr, int percent);
    @FastNative private native void setZoomAnchor(long ptr, float sourceX, float sourceY, float fracX, float fracY);
    @FastNative private native void clearZoomAnchor(long ptr);
    @FastNative private native void setFollowCursorPan(long ptr, boolean enabled);
    @FastNative private native long getCursorPosition(long ptr);
    @FastNative private native void sendSync(long ptr, int serial);
    private native void sendFinger(long ptr,int op,int serial,float x,float y,float scale);

    private int fingerSerial, fingerKind;

    public void probeFinger(float x,float y,float surfacePixelsPerDp) {
        if (++fingerSerial==0) ++fingerSerial;
        fingerKind=0;
        float scale=surfacePixelsPerDp*Math.min(inputSourceWidth/inputViewport.width(),
                                               inputSourceHeight/inputViewport.height());
        sendFinger(mNativeContext,0,fingerSerial,x,y,scale);
    }

    @Keep private void onFingerTarget(int serial,int kind) {
        if (serial!=fingerSerial) return;
        fingerKind=kind;
    }

    public int fingerTarget() { return fingerKind; }
    public void dragFinger(int action,float x,float y) {
        int op=action==MotionEvent.ACTION_MOVE?3:action==MotionEvent.ACTION_UP?4:5;
        lastInput = SystemClock.uptimeMillis();
        sendFinger(mNativeContext,op,fingerSerial,x,y,0);
    }

    public void pressFinger(boolean drag,float x,float y) {
        lastInput = SystemClock.uptimeMillis();
        sendFinger(mNativeContext,drag?2:1,fingerSerial,x,y,0);
    }

    // Public API stays free of the native pointer; it's threaded through to an overload below.
    /** Returns false when the view is detached and has no native side to take the socket; the fd is then closed. */
    public boolean connect(int fd) {
        if (mNativeContext == 0) {
            // Detached: the native side is gone and cannot take the socket, close it rather than leak the fd
            if (fd >= 0) {
                try {
                    ParcelFileDescriptor.adoptFd(fd).close();
                } catch (java.io.IOException ignored) {
                }
            }
            return false;
        }
        connect(mNativeContext, fd);
        if (fd >= 0) layerOutputChanged(true);
        return true;
    }
    @FastNative private static native void connect(long ptr, int fd);

    public boolean connected() { return connected(mNativeContext); }
    @CriticalNative private static native boolean connected(long ptr);

    public void startLogcat(int fd) { startLogcat(mNativeContext, fd); }
    @FastNative private static native void startLogcat(long ptr, int fd);

    public void adjustRendererZoom(int delta) {
        rendererZoom = MathUtils.clamp(rendererZoom + delta, 100, 400);
        if (rendererZoom != 100) stopLive();
        setRendererZoom(mNativeContext, Math.round(rendererZoom));
        layerOutputChanged(false);
    }

    /** Multiplies the current zoom by {@code factor}; returns the resulting percentage (100-400). */
    public int adjustRendererZoomByFactor(float factor) {
        rendererZoom = MathUtils.clamp(rendererZoom * factor, 100f, 400f);
        if (rendererZoom != 100) stopLive();
        setRendererZoom(mNativeContext, Math.round(rendererZoom));
        layerOutputChanged(false);
        return Math.round(rendererZoom);
    }

    /** Pins a source point to a fraction of the viewport, so pan follows a pinch instead of the cursor. */
    public void setPinchZoomFocus(float sourceX, float sourceY, float fracX, float fracY) {
        setZoomAnchor(mNativeContext, sourceX, sourceY, fracX, fracY);
    }

    /** Resumes normal cursor-following pan once a pinch ends. */
    public void clearPinchZoomFocus() {
        clearZoomAnchor(mNativeContext);
    }

    /** The real X11 pointer position - unlike RenderData's copy, always accurate in trackpad mode. */
    public PointF getRealCursorPosition() {
        long packed = getCursorPosition(mNativeContext);
        return new PointF((float) (packed >>> 32), (float) (packed & 0xFFFFFFFFL));
    }

    public interface SyncListener { void onSyncReply(int serial); }
    private SyncListener mSyncListener;

    /** Notifies {@code listener} once a barrier sent via {@link #sendSync} has been applied server-side. */
    public void setSyncListener(SyncListener listener) {
        mSyncListener = listener;
    }

    /** Asks the X server to echo {@code serial} back once every event sent before this one has actually been applied. */
    public void sendSync(int serial) {
        sendSync(mNativeContext, serial);
    }

    @Keep
    @SuppressWarnings("unused")
    private void onSyncReply(int serial) {
        if (mSyncListener != null)
            mSyncListener.onSyncReply(serial);
    }

    /** The portion of the X11 screen currently visible, in X11 screen coordinates. */
    public RectF getInputSourceRect() {
        return new RectF(inputSourceLeft, inputSourceTop, inputSourceLeft + inputSourceWidth, inputSourceTop + inputSourceHeight);
    }

    /** The on-screen rect the picture is drawn into; stable across pan/zoom, unlike getInputSourceRect(). */
    public Rect getInputViewport() {
        return new Rect(inputViewport);
    }

    public void resetRendererZoom() {
        rendererZoom = 100f;
        setRendererZoom(mNativeContext, Math.round(rendererZoom));
        layerOutputChanged(false);
    }

    public void onPictureInPictureModeChanged(boolean isInPictureInPictureMode) {
        freezeDimensions(isInPictureInPictureMode);
        // Zooming a floating window makes no sense, but the zoom is restored along with the size.
        setRendererZoom(mNativeContext, isInPictureInPictureMode ? 100 : Math.round(rendererZoom));
    }

    private boolean receiverCursor, localCursorHidden, browserCursor, fingerCursorHidden;

    /** A mouse routed straight to the virtual desktop bypasses the controller activity. */
    public boolean isFingerCursorHidden() { return fingerCursorHidden; }

    public void setFingerCursorHidden(boolean hidden) {
        if (fingerCursorHidden==hidden) return;
        fingerCursorHidden=hidden;
        hideCursor();
    }
    private void hideCursor() { setCursorHidden(mNativeContext, localCursorHidden || receiverCursor || browserCursor || fingerCursorHidden); }
    /** Hides the X cursor while Android's own pointer stands in for it. */
    public void setCursorHidden(boolean hidden) {
        localCursorHidden = hidden;
        hideCursor();
    }

    /** The same for a browser's pointer. On its own: Android's comes and goes meanwhile (MainActivity.applyPointerMode). */
    public void setBrowserCursor(boolean shown) {
        browserCursor = shown;
        hideCursor();
    }

    /** Keep the X pointer moving, but draw its sprite only on the wireless receiver. */
    public void setReceiverCursor(boolean remote) {
        receiverCursor = remote;
        hideCursor();
    }
    private native void setCursorHidden(long ptr, boolean hidden);

    /** When the user last did something on the desktop. Unlike getLastInputTimestamp, a window coming into focus does not count. */
    public static volatile long lastInput;

    public void sendMouseEvent(float x, float y, int whichButton, boolean buttonDown, boolean relative) { lastInput = SystemClock.uptimeMillis(); sendMouseEvent(mNativeContext, x, y, whichButton, buttonDown, relative); }
    @FastNative private native void sendMouseEvent(long ptr, float x, float y, int whichButton, boolean buttonDown, boolean relative);

    public void sendTouchEvent(int action, int id, int x, int y) { lastInput = SystemClock.uptimeMillis(); sendTouchEvent(mNativeContext, action, id, x, y); }
    @FastNative private native void sendTouchEvent(long ptr, int action, int id, int x, int y);

    public void sendStylusEvent(float x, float y, int pressure, int tiltX, int tiltY, int orientation, int buttons, boolean eraser, boolean mouseMode) { lastInput = SystemClock.uptimeMillis(); sendStylusEvent(mNativeContext, x, y, pressure, tiltX, tiltY, orientation, buttons, eraser, mouseMode); }
    @FastNative private native void sendStylusEvent(long ptr, float x, float y, int pressure, int tiltX, int tiltY, int orientation, int buttons, boolean eraser, boolean mouseMode);

    public void requestStylusEnabled(boolean enabled) { requestStylusEnabled(mNativeContext, enabled); }
    @FastNative private native void requestStylusEnabled(long ptr, boolean enabled);

    public void sendLockKeysState(int state) { sendLockKeysState(mNativeContext, state); }
    @FastNative private native void sendLockKeysState(long ptr, int state);

    public boolean sendKeyEvent(int scanCode, int keyCode, boolean keyDown) { lastInput = SystemClock.uptimeMillis(); return sendKeyEvent(mNativeContext, scanCode, keyCode, keyDown); }
    @FastNative private native boolean sendKeyEvent(long ptr, int scanCode, int keyCode, boolean keyDown);

    public void sendLayoutKey(int keysym, boolean down) { lastInput = SystemClock.uptimeMillis(); sendLayoutKey(mNativeContext, keysym, down); }
    @FastNative private native void sendLayoutKey(long ptr, int keysym, boolean down);

    private final com.termux.x11.input.KeyboardCtrl keyboardCtrl =
            new com.termux.x11.input.KeyboardCtrl((scan, down) -> sendKeyEvent(scan, 0, down));
    /** A key held on the hardware keyboard, by scan code. */
    public void sendKeyboardKey(int scan, boolean down) { keyboardCtrl.key(scan, down); }

    public void sendTextEvent(byte[] text) { lastInput = SystemClock.uptimeMillis(); keyboardCtrl.without(() -> sendTextEvent(mNativeContext, text)); }
    @FastNative private native void sendTextEvent(long ptr, byte[] text);

    public boolean requestConnection() { return requestConnection(mNativeContext); }
    @CriticalNative private static native boolean requestConnection(long ptr);

    @CriticalNative public static native long getLastInputTimestamp();
    @CriticalNative public static native void markUserActivity();

    static {
        System.loadLibrary("Xlorie");
    }
}
