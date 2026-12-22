// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11.screenshare;

import com.termux.x11.LorieView;
import com.termux.x11.mac.Passthrough;
import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.PixelCopy;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;

import com.termux.x11.app.R;

/**
 * A connected Mac's screen (macOS Screen Sharing), full screen on the display it was started on: the Mac's H.264,
 * decoded by the phone's hardware into this SurfaceView. It only shows the picture: the connection (and xdesx's
 * input to it, ScreenShareInput) belongs to ScreenShareSession and outlives this screen, so taking the Mac off the
 * screen to use a Linux or Android app and coming back keeps the Mac connected. Ends itself when the connection
 * ends.
 */
public final class ScreenShareActivity extends Activity implements SurfaceHolder.Callback, ScreenShareSession.PictureListener {
    public static final String EXTRA_HOST = "host";

    private static final java.util.concurrent.ConcurrentMap<String,ScreenShareActivity> viewers=new java.util.concurrent.ConcurrentHashMap<>();
    private static ScreenShareActivity onDisplay(int display){
        for(ScreenShareActivity a:viewers.values()) if(a.acceptsInput(display))return a;
        return null;
    }
    private volatile boolean resumed;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private String hostId;
    private SurfaceView view;
    private com.termux.x11.ScreenShareInput desktopInput;
    /** The picture's gestures: the phone's own logic, one implementation with its desktop (PictureTouch). */
    private io.github.n2ray.xdesx.input.PictureTouch picture;
    private io.github.n2ray.xdesx.input.Tuning pictureTuning;
    private final io.github.n2ray.xdesx.input.Touches touches = new io.github.n2ray.xdesx.input.Touches();
    private android.view.View surface;
    private final java.util.Map<Integer, io.github.n2ray.xdesx.input.MouseButtons> mice = new java.util.HashMap<>();
    private final int[] pictureOrigin=new int[2];

    // X gives coordinates in this virtual display. Use the same Mac input session as HDMI.
    public static boolean windowPointer(int display, int op, int x, int y) {
        ScreenShareActivity a = onDisplay(display);
        if (a == null || !a.acceptsInput(display)) return false;
        boolean smoothScroll=op==12 || op==13;
        int px=smoothScroll?(short)(x>>>16):x, py=smoothScroll?(short)x:y;
        a.ui.post(() -> {
            if (!a.acceptsInput(display) || a.view.getWidth() < 1 || a.view.getHeight() < 1) return;
            if (a.phonePointer) {
                a.phonePointer = false;
                if (a.arrow != null) a.arrow.setVisibility(View.GONE);
            }
            a.view.getLocationOnScreen(a.pictureOrigin);
            float fx = (float)(px - a.pictureOrigin[0]) / Math.max(1,a.view.getWidth()-1);
            float fy = (float)(py - a.pictureOrigin[1]) / Math.max(1,a.view.getHeight()-1);
            int b = op & 15;
            boolean inside = fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1;
            if (!inside && (smoothScroll || (op < 32 && a.windowButtons == 0))) return;
            if (smoothScroll) {
                float delta=Float.intBitsToFloat(y);
                if (!Float.isFinite(delta)) return;
                a.desktopInput.scrollAt(fx,fy,op==13?delta:0,op==12?delta:0);
                return;
            }
            a.desktopInput.moveToFraction(fx, fy);
            if (op == 6) return;
            boolean down = op < 32;
            if (b <= 3) {
                if (down) a.windowButtons |= 1 << b; else a.windowButtons &= ~(1 << b);
                a.desktopInput.button(b, down);
            } else if (down) {
                a.desktopInput.scrollFine(b == 4 ? -1 : b == 5 ? 1 : 0,
                        b == 6 ? -1 : b == 7 ? 1 : 0, io.github.n2ray.xdesx.input.Input.WHEEL);
            }
        });
        return true;
    }
    private interface RemoteInput {
        void send(com.termux.x11.ScreenShareInput input);
    }

    // Socket events arrive on the proxy thread. Serialize them with HDMI and touchpad events,
    // and recheck the display after posting in case the activity moved during a fullscreen switch.
    private static boolean toViewer(int display, RemoteInput event) {
        ScreenShareActivity a = onDisplay(display);
        if (a == null || !a.acceptsInput(display)) return false;
        a.runOnUiThread(() -> {
            if (a.acceptsInput(display)) event.send(a.desktopInput);
        });
        return true;
    }

    public static boolean sendKeysym(int display, int scan, int keysym, boolean down) {
        return toViewer(display, input -> input.keyWithLayout(scan, keysym, down));
    }

    /** UI thread only. Bind a held gesture to this viewer even if the focused window changes. */
    public static com.termux.x11.ScreenShareInput padTarget(int display) {
        ScreenShareActivity viewer = onDisplay(display);
        return viewer == null ? null : viewer.desktopInput;
    }

    public static boolean sendScan(int display, int scan, boolean down) {
        return sendKeysym(display, scan, 0, down);
    }

    /** The key as a Mac names it: Command is Command, whatever a PC keyboard's Ctrl becomes. */
    public static boolean sendMacKey(int display, int scan, boolean down) {
        return toViewer(display, input -> input.gestureKey(scan, down));
    }

    public static boolean sendText(int display, String text) {
        return toViewer(display, input -> input.text(text));
    }

    public static void releaseInput(int display) {
        ScreenShareActivity a = onDisplay(display);
        if (a == null || !a.acceptsInput(display)) return;
        a.runOnUiThread(() -> {
            if (a.acceptsInput(display)) a.releaseDesktopInput();
        });
    }

    private void releaseDesktopInput() {
        ui.removeCallbacks(endLocator);
        shake.reset();
        setLocating(false);
        windowButtons = 0;
        pictureScrollDisplay = -1;
        mice.clear();
        padButtons = 0;
        if (picture != null) picture.cancel();
        if (desktopInput != null) desktopInput.releaseAll();
    }

    private int padButtons;
    private android.hardware.input.InputManager devices;
    private final android.hardware.input.InputManager.InputDeviceListener deviceListener =
            new android.hardware.input.InputManager.InputDeviceListener() {
        public void onInputDeviceAdded(int id) {}
        public void onInputDeviceChanged(int id) {}
        public void onInputDeviceRemoved(int id) {
            desktopInput.releaseDevice(id);
            mice.remove(id);
        }
    };

    private int windowButtons;
    private boolean acceptsInput(int display) {
        return resumed && viewers.get(hostId) == this && desktopInput != null && getDisplay() != null
                && getDisplay().getDisplayId() == display;
    }
    private Passthrough forwarding;
    private CursorUpdates.Shape sentShape;
    private int sentWidth;
    private final java.util.concurrent.ExecutorService cursorWriter = java.util.concurrent.Executors.newSingleThreadExecutor();
    private boolean cursorPending;
    private int sentX = -2, sentY = -2;
    private final Runnable checkRoute = new Runnable() {
        public void run() {
            if (!resumed || isFinishing() || isDestroyed() || session == null || viewers.get(hostId) != ScreenShareActivity.this) return;
            int id = getDisplay() == null ? -1 : getDisplay().getDisplayId();
            boolean eligible = pictureSurfaceReady && !isInMultiWindowMode() && !isInPictureInPictureMode()
                    && sleepCover == null && connecting == null && !session.asleep && !ui.hasCallbacks(resizeMode)
                    && (desktopInput == null || !desktopMediaPaused);
            com.termux.x11.XdesxApp app = (com.termux.x11.XdesxApp)getApplication();
            boolean hevc = "hevc".equals(session.codecName());
            Passthrough.Provider provider = eligible ? app.directMac(id, desktopInput != null, hevc) : null;
            // An AVC-only target must also be able to trigger the HEVC -> AVC media switch.
            if (eligible && hevc && provider == null && app.directMac(id, desktopInput != null, false) != null)
                session.preferCastAvc(ScreenShareActivity.this);
            Passthrough next = session.route(ScreenShareActivity.this, id, provider);
            if (next != forwarding) {
                forwarding = next;
                sentWidth = 0;
            }
            sendCursor();
            ui.postDelayed(this, 150);
        }
    };

    // Coalesce pointer movement while a TCP write is pending. Never write the network on the UI thread.
    private void sendCursor() {
        Passthrough p = forwarding;
        if (p == null || cursorPending || !resumed || view.getWidth() < 2 || cursorWriter.isShutdown()) return;
        int width = view.getWidth();
        CursorUpdates.Shape shape = shownShape;
        boolean changed = sentWidth != width || shape != sentShape;
        if (!changed && sentX == pointerX && sentY == pointerY) return;
        sentWidth = width;
        sentShape = shape;
        sentX = pointerX;
        sentY = pointerY;
        float x = Math.max(0, Math.min(1, (float)sentX/session.pictureW()));
        float y = Math.max(0, Math.min(1, (float)sentY/session.pictureH()));
        boolean inside = sentX >= 0 && sentY >= 0;
        android.graphics.Bitmap image = null;
        if (changed) {
            if (shape != null) image = shape.bitmap;
            else {
                image = android.graphics.Bitmap.createBitmap(arrow.w(), arrow.h(), android.graphics.Bitmap.Config.ARGB_8888);
                arrow.drawDefault(new android.graphics.Canvas(image));
            }
        }
        final android.graphics.Bitmap bitmap = image;
        float hotX = (shape == null ? arrow.tip : shape.hotX) / (float)width;
        float hotY = (shape == null ? arrow.tip : shape.hotY) / (float)width;
        long queuedNs = System.nanoTime();
        cursorPending = true;
        cursorWriter.execute(() -> {
            try {
                if (bitmap != null && p.alive()) {
                    java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
                    if (bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, out))
                        p.cursorShape(out.toByteArray(), 0, out.size(), (float)bitmap.getWidth()/width,
                                (float)bitmap.getHeight()/width, hotX, hotY);
                }
                if (p.alive()) p.cursorPosition(x, y, inside, queuedNs);
            } finally {
                ui.post(() -> { cursorPending = false; sendCursor(); });
            }
        });
    }

    @Override protected void onResume() { super.onResume(); resumed = true; ui.removeCallbacks(checkRoute); ui.post(checkRoute); ui.removeCallbacks(sleepCheck); ui.postDelayed(sleepCheck, 5000); }

    /** No picture from the Mac for this long (an idle Mac still sends one every few seconds, at most ~20 s apart). */
    private static final long ASLEEP_MS = 60_000;
    /** Once the picture stood still for this long it is looked at: a magenta one is a sleeping Mac's, no need to wait. */
    private static final long LOOK_MS = 1500;
    private com.termux.x11.SleepCover sleepCover;
    private long lookedAt;
    /** Covered for its colour: goes again by itself when the Mac sends a real picture. */
    private boolean colourCover;

    private void cover(FrameLayout frame, ScreenShareSession s, boolean colour) {
        s.asleep = true;
        colourCover = colour;
        sleepCover = new com.termux.x11.SleepCover(this, getDisplay(), getString(R.string.xd_ss_asleep));
        sleepCover.setOnClickListener(v -> s.wake());
        frame.addView(sleepCover, new FrameLayout.LayoutParams(-1, -1));
    }

    private void uncover() {
        ((android.view.ViewGroup) sleepCover.getParent()).removeView(sleepCover);
        sleepCover = null;
    }

    /** Looks at each last picture once, again if it may not have been on screen yet or could not be read. */
    private void look(FrameLayout frame, ScreenShareSession s) {
        long at = s.lastFrameMs();
        if (at == lookedAt || !pictureSurfaceReady || view.getWidth() < 1 || !view.getHolder().getSurface().isValid()) return;
        lookedAt = s.idleFor(100) ? at : 0;
        Bitmap bm = Bitmap.createBitmap(16, 9, Bitmap.Config.ARGB_8888);
        PixelCopy.request(view, bm, result -> {
            int[] pixels = new int[16 * 9];
            bm.getPixels(pixels, 0, 16, 0, 0, 16, 9);
            bm.recycle();
            if (result != PixelCopy.SUCCESS) lookedAt = 0;
            if (result != PixelCopy.SUCCESS || s != session || isFinishing() || isDestroyed() || connecting != null) return;
            boolean asleep = ScreenShareSession.asleepPicture(pixels);
            if (asleep && sleepCover == null && s.idleFor(LOOK_MS)) cover(frame, s, true);
            else if (!asleep && sleepCover != null && colourCover && s.asleep) {
                s.asleep = false;
                uncover();
            }
        }, ui);
    }

    private final Runnable sleepCheck = new Runnable() {
        @Override public void run() {
            ScreenShareSession s = session;
            if (s == null || isFinishing() || isDestroyed()) return;
            FrameLayout frame = view != null && view.getParent() instanceof FrameLayout ? (FrameLayout) view.getParent() : null;
            if (sleepCover == null && frame != null && connecting == null) {
                if (s.idleFor(ASLEEP_MS)) cover(frame, s, false);
                else if (s.idleFor(LOOK_MS)) look(frame, s);
            } else if (sleepCover != null) {
                if (s.asleep) {
                    // still asleep: wait for a press, or for a real picture after a magenta one
                    if (colourCover && frame != null) look(frame, s);
                } else if (s.lastFrameMs() > s.wokenMs) {
                    uncover();  // a picture again
                } else {
                    sleepCover.text(getString(R.string.xd_ss_waking));
                }
            }
            ui.postDelayed(this, 1000);
        }
    };
    @Override protected void onPause() {
        resumed = false;
        ui.removeCallbacks(checkRoute);
        forwarding = null;
        if (session != null) session.route(this, -1, null);
        ui.removeCallbacks(sleepCheck);
        phonePointer = false;
        if (desktopInput != null && arrow != null) arrow.setVisibility(View.GONE);
        releaseDesktopInput();
        super.onPause();
    }

    public interface PadControls {
        boolean handle(int x, int y, int op, int button, boolean down);
    }
    private boolean phonePointer;
    private final float[] padPosition = new float[2];

    public static boolean fullscreenPadReady(int display) {
        ScreenShareActivity a = onDisplay(display);
        return a != null && a.acceptsInput(display) && a.view != null &&
                a.view.getWidth() > 0 && a.view.getHeight() > 0;
    }

    public interface PictureOverlay {
        boolean covers(int displayX, int displayY);
    }

    private int pictureScrollDisplay = -1;
    private float pictureScrollX, pictureScrollY;

    // Phone viewport coordinates have already been transformed to target display pixels.
    // A surface may be centered inside that display with letterbox bars.
    private boolean picturePoint(float x, float y, PictureOverlay overlay) {
        if (view == null || !Float.isFinite(x) || !Float.isFinite(y)) return false;
        view.getLocationOnScreen(pictureOrigin);
        float localX = x - pictureOrigin[0], localY = y - pictureOrigin[1];
        int w = view.getWidth(), h = view.getHeight();
        if (localX < 0 || localY < 0 || localX >= w || localY >= h ||
                (overlay != null && overlay.covers((int)x, (int)y))) return false;
        padPosition[0] = Math.min(1f, localX / Math.max(1, w - 1));
        padPosition[1] = Math.min(1f, localY / Math.max(1, h - 1));
        return true;
    }

    /** A live viewer owns the whole surface, including a gesture starting in a letterbox or overlay. */
    public static boolean beginPictureScroll(int display, float x, float y, PictureOverlay overlay) {
        ScreenShareActivity a = onDisplay(display);
        if (a == null) return false;
        a.pictureScrollDisplay = -1;
        if (a.picturePoint(x, y, overlay)) {
            a.pictureScrollDisplay = display;
            a.pictureScrollX = x;
            a.pictureScrollY = y;
            a.desktopInput.moveToFraction(a.padPosition[0], a.padPosition[1]);
        }
        return true;
    }

    /** Wheel deltas are fractional detents, positive to the right and down. */
    public static void scrollPicture(int display, float horizontal, float vertical, PictureOverlay overlay) {
        ScreenShareActivity a = onDisplay(display);
        if (a == null || a.pictureScrollDisplay != display ||
                !Float.isFinite(horizontal) || !Float.isFinite(vertical)) return;
        if (!a.picturePoint(a.pictureScrollX, a.pictureScrollY, overlay)) {
            a.pictureScrollDisplay = -1;
            return;
        }
        a.desktopInput.scrollAt(a.padPosition[0], a.padPosition[1], vertical, horizontal);
    }

    public static void endPictureScroll(int display) {
        ScreenShareActivity a = onDisplay(display);
        if (a != null) a.pictureScrollDisplay = -1;
    }

    public static boolean pictureContextClick(int display, float x, float y, PictureOverlay overlay) {
        ScreenShareActivity a = onDisplay(display);
        if (a == null) return false;
        if (a.picturePoint(x, y, overlay)) {
            a.desktopInput.moveToFraction(a.padPosition[0], a.padPosition[1]);
            // The touchscreen must not release a right button held on a physical device or the pad.
            a.desktopInput.deviceButton(Integer.MIN_VALUE, 3, true);
            a.desktopInput.deviceButton(Integer.MIN_VALUE, 3, false);
        }
        return true;
    }

    /** A browser's mouse at this pixel of the display. The arrow is drawn there, as for the phone's touchpad. */
    public static void picturePointer(int display, float x, float y, PadControls controls) {
        ScreenShareActivity a = onDisplay(display);
        if (a == null || !a.acceptsInput(display) || !a.picturePoint(x, y, null)) return;
        a.phonePointer = true;
        a.desktopInput.moveToFraction(a.padPosition[0], a.padPosition[1]);
        if (controls != null) controls.handle((int)x, (int)y, 1, 0, false);
    }

    /** The phone controller and the viewer share the main thread and the authenticated input session. */
    public static boolean fullscreenPad(int display, int op, float x, float y, PadControls controls) {
        ScreenShareActivity a = onDisplay(display);
        if (!fullscreenPadReady(display)) return false;
        a.phonePointer = true;
        if (op == 1) a.desktopInput.moveOnPicture(x,y,a.view.getWidth(),a.view.getHeight());
        if (!a.desktopInput.pointerPlace(a.padPosition)) return false;
        a.view.getLocationOnScreen(a.pictureOrigin);
        int px = a.pictureOrigin[0] + Math.round(a.padPosition[0] * (a.view.getWidth() - 1));
        int py = a.pictureOrigin[1] + Math.round(a.padPosition[1] * (a.view.getHeight() - 1));
        boolean handled = controls != null && controls.handle(px, py, op, (int)x, y != 0);
        int bit = op == 2 ? 1 << (int)x : 0;
        if (handled && !(op == 2 && y == 0 && (a.padButtons & bit) != 0)) return true;
        if (op == 2) {
            if (y != 0) a.padButtons |= bit; else a.padButtons &= ~bit;
            a.desktopInput.button((int)x, y != 0);
        }
        if (op == 3) a.desktopInput.scrollFine(y,x,io.github.n2ray.xdesx.input.Input.WHEEL);
        return true;
    }

    /**
     * The picture for fingers, its pixels being the picture's: what they do is the phone's own gestures (PictureTouch,
     * the same engine as xdesx's desktop) reaching the Mac's absolute pointer. Only what a SurfaceView cannot say
     * stays in this Activity: where the pointer is, and that a touch off the picture (a letterbox bar) is not the
     * Mac's.
     */
    private final class PictureSurface extends android.view.View {
        PictureSurface(android.content.Context c) {
            super(c);
            setSoundEffectsEnabled(false);
            setClickable(true);   // the fingers of one gesture keep coming here
            setWillNotDraw(true); // or the whole window is blended over the picture on every frame (placeArrow)
        }

        private boolean reportingTap;
        @Override public boolean performClick() {
            super.performClick();
            if (!reportingTap && desktopInput != null) {
                desktopInput.button(io.github.n2ray.xdesx.input.Input.LEFT, true);
                desktopInput.button(io.github.n2ray.xdesx.input.Input.LEFT, false);
            }
            return true;
        }

        @Override public boolean onTouchEvent(android.view.MotionEvent e) {
            if (picture == null) return false;
            if (e.getActionMasked() == android.view.MotionEvent.ACTION_DOWN) {
                hidePhonePointer();
                // 自然滚动 is the phone's one setting for every surface (INPUT.md §3.1, xdesx-panel's "reverse" in
                // XdesxPanelState): the picture scrolls as its desktop does, and a change is used at the next touch
                pictureTuning.naturalScroll = getSharedPreferences("xdesx-panel", MODE_PRIVATE).getBoolean("reverse", false);
                picture.bounds(getWidth(), getHeight());
            }
            if (e.getActionMasked() == android.view.MotionEvent.ACTION_MOVE)
                for (int i = 0; i < e.getHistorySize(); i++)
                    picture.onTouch(com.termux.x11.MotionTouches.fill(touches, e, i));
            picture.onTouch(com.termux.x11.MotionTouches.fill(touches, e));
            if (picture.tapped()) {
                reportingTap = true;
                try { performClick(); } finally { reportingTap = false; }
            }
            return true;
        }
    }

    /** The pointer is the finger's now: the arrow xdesx drew for the phone's own pointer goes. */
    private void hidePhonePointer() {
        if (!phonePointer) return;
        phonePointer = false;
        if (arrow != null) arrow.setVisibility(View.GONE);
    }

    /** A finger on the picture itself, or on a letterbox bar beside it. */
    private boolean onPicture(android.view.MotionEvent e) {
        view.getLocationOnScreen(pictureOrigin);
        float x = e.getRawX() - pictureOrigin[0], y = e.getRawY() - pictureOrigin[1];
        return x >= 0 && y >= 0 && x < view.getWidth() && y < view.getHeight();
    }

    /**
     * A mouse's pointer over the picture: it is placed where the mouse is, its buttons and wheel go as they are
     * (a mouse does not tap, drag or long press). Fingers are the picture's own (PictureSurface).
     */
    private boolean desktopPointer(android.view.MotionEvent e) {
        if (desktopInput==null || view==null || view.getWidth()==0 || view.getHeight()==0) return false;
        if (phonePointer) {
            phonePointer = false;
            if (arrow != null) arrow.setVisibility(View.GONE);
        }
        view.getLocationOnScreen(pictureOrigin);
        int action=e.getActionMasked();
        if (!e.isFromSource(android.view.InputDevice.SOURCE_MOUSE)) {
            // A finger that lands off the picture is xdesx's, and does nothing: half a gesture must not reach the Mac
            return action == android.view.MotionEvent.ACTION_DOWN && !onPicture(e);
        }
        float x=(e.getRawX()-pictureOrigin[0])/Math.max(1,view.getWidth()-1), y=(e.getRawY()-pictureOrigin[1])/Math.max(1,view.getHeight()-1);
        boolean inside=x>=0 && x<=1 && y>=0 && y<=1;
        int device = e.getDeviceId();
        io.github.n2ray.xdesx.input.MouseButtons buttons = mice.get(device);
        if (!inside && (buttons == null || !buttons.holding()) && action!=android.view.MotionEvent.ACTION_UP
                && action!=android.view.MotionEvent.ACTION_CANCEL) return true;
        desktopInput.moveToFraction(x,y);
        if (buttons == null) {
            buttons = new io.github.n2ray.xdesx.input.MouseButtons();
            mice.put(device, buttons);
        }
        buttons.event(action,e.getActionButton(),e.getButtonState(),
            (button, down) -> desktopInput.deviceButton(device, button, down));
        if (action==android.view.MotionEvent.ACTION_SCROLL)
            desktopInput.scrollFine(-e.getAxisValue(android.view.MotionEvent.AXIS_VSCROLL),
                e.getAxisValue(android.view.MotionEvent.AXIS_HSCROLL),0);
        return true;
    }
    @Override public boolean dispatchTouchEvent(android.view.MotionEvent e) {
        return desktopPointer(e) || super.dispatchTouchEvent(e);
    }
    @Override public boolean dispatchGenericMotionEvent(android.view.MotionEvent e) {
        return (e.isFromSource(android.view.InputDevice.SOURCE_MOUSE) && desktopPointer(e)) || super.dispatchGenericMotionEvent(e);
    }
    /** Physical key delivered to the phone controller while a Mac viewer owns its target display. UI thread. */
    public static boolean sendPhysical(int display, android.view.KeyEvent e) {
        ScreenShareActivity a = onDisplay(display);
        return a != null && a.acceptsInput(display) && a.physicalKey(e);
    }

    private boolean physicalKey(android.view.KeyEvent e) {
        if (desktopInput != null && e.getScanCode() > 0 &&
                (e.getAction() == android.view.KeyEvent.ACTION_DOWN || e.getAction() == android.view.KeyEvent.ACTION_UP)) {
            int layoutMeta = e.getMetaState() & ~(android.view.KeyEvent.META_CTRL_MASK |
                android.view.KeyEvent.META_META_MASK);
            // AltGr can select a third level; ordinary Alt remains the Mac's Option shortcut.
            if ((layoutMeta & android.view.KeyEvent.META_ALT_RIGHT_ON) == 0)
                layoutMeta &= ~android.view.KeyEvent.META_ALT_MASK;
            int sym = com.termux.x11.ScreenShareInput.hardwareCharacterKeysym(e.getUnicodeChar(layoutMeta));
            if (desktopInput.deviceKey(e.getDeviceId(), e.getScanCode(), sym, e.getAction() == android.view.KeyEvent.ACTION_DOWN))
                return true;
        }
        return false;
    }

    @Override public boolean dispatchKeyEvent(android.view.KeyEvent e) {
        return physicalKey(e) || super.dispatchKeyEvent(e);
    }
    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (!focus) releaseDesktopInput();
    }

    /** Like the desktop, whose layers always ask for a rate. With a Mac in fullscreen none did, and HyperOS at times gave
     *  the monitor the number of the phone's idle mode, 1280x1024 there, for some 40 ms. The surface is made on the
     *  window's display and kept when the window moves, so this is called again then. */
    private void preferRate() {
        if (LorieView.realDisplay.test(getDisplay()))
            LorieView.preferDesktopRate(view.getHolder().getSurface(), getDisplay(), getDisplay().getDisplayId());
    }
    /** The pointer: Screen Sharing's fast mode does not put the Mac's cursor in the picture, so it is drawn here. */
    private ArrowView arrow;
    private int pointerX = -1, pointerY = -1;
    private ScreenShareSession session;
    private boolean sampling;
    private Runnable resizeMode,fitPicture;

    public static boolean isShowing(String hostId) {
        ScreenShareActivity a = viewers.get(hostId);
        return a != null && hostId.equals(a.hostId) && !a.isFinishing();
    }

    /** Where xdesx's pointer is on this Mac's screen, in its pixels (ScreenShareInput). Any thread. */
    public static void pointerAt(String hostId, int x, int y, boolean dragging) {
        if (Looper.myLooper() != Looper.getMainLooper()) {
            new Handler(Looper.getMainLooper()).post(() -> pointerAt(hostId, x, y, dragging));
            return;
        }
        ScreenShareActivity a = viewers.get(hostId);
        if (a == null || !hostId.equals(a.hostId) || a.isFinishing()) {
            logArrow("no screen for " + hostId + " (showing " + (a != null ? a.hostId : "none") + ")");
            return;
        }
        a.pointerX = x;
        a.pointerY = y;
        if (dragging || !a.resumed || (a.desktopInput!=null && desktopMediaPaused)) {
            a.shake.reset();
        } else if (a.session!=null && a.view!=null && a.view.getWidth()>1 && a.view.getHeight()>1) {
            float px=(float)x*a.view.getWidth()/a.session.pictureW();
            float py=(float)y*a.view.getHeight()/a.session.pictureH();
            float travel=Math.max(12f,Math.min(a.view.getWidth(),a.view.getHeight())*0.04f);
            if (a.shake.move(px,py,travel,android.os.SystemClock.uptimeMillis())) {
                a.setLocating(true);
                a.ui.removeCallbacks(a.endLocator);
                a.ui.postDelayed(a.endLocator,700);
            }
        }
        a.placeArrow();
        a.sendCursor();
    }

    private final CursorShake shake=new CursorShake();
    private boolean locating;
    private CursorUpdates.Shape shownShape;
    private final Runnable endLocator=()->setLocating(false);

    private void setLocating(boolean value) {
        if (locating==value) return;
        locating=value;
        updateCursor();
    }

    private static long arrowLoggedAt;

    /** At most once every 2 s: the pointer is drawn or why not. */
    private static void logArrow(String what) {
        long now = android.os.SystemClock.uptimeMillis();
        if (now - arrowLoggedAt < 2000) return;
        arrowLoggedAt = now;
        Log.i(ScreenShareSession.TAG, "pointer " + what);
    }

    @Override public void cursorChanged(CursorUpdates.Shape shape) {
        if (arrow == null) return;
        arrow.shape=shape;
        updateCursor();
    }

    /** UI scale can change without resizing the Mac picture, especially in fixed 1080p mode. */
    public static void refreshDesktopCursors() {
        for (ScreenShareActivity a : viewers.values()) {
            if (a.desktopInput != null && a.arrow != null && a.arrow.u != a.desktopCursorScale())
                a.updateCursor();
        }
    }

    private float desktopCursorScale() {
        android.view.Display d = getDisplay();
        return ((com.termux.x11.XdesxApp)getApplication()).desktopCursorScale(d == null ? -1 : d.getDisplayId());
    }

    private void updateCursor() {
        if (arrow==null) return;
        CursorUpdates.Shape shape=arrow.shape;
        // A Mac arrow is 17x23 points even on HiDPI. In xdesx it should follow the desktop
        // controls, not shrink with a small Mac window or grow when a fixed 1080p picture fills the screen.
        float picture;
        if (desktopInput != null) {
            picture = desktopCursorScale();
            arrow.setScale(picture);
        } else {
            ScreenShareSizing z=session==null?null:session.sizing;
            float desktopW=z==null || session.width<1 ? 0 : (float)z.desktopW*session.pictureW()/session.width;
            picture=desktopW<1 || view==null || view.getWidth()<1 ? 1f : view.getWidth()/desktopW;
        }
        if (shape!=null && Math.abs(picture-1f)>0.02f) {
            int w=Math.max(1,Math.round(shape.bitmap.getWidth()*picture)), h=Math.max(1,Math.round(shape.bitmap.getHeight()*picture));
            shape=new CursorUpdates.Shape(android.graphics.Bitmap.createScaledBitmap(shape.bitmap,w,h,true),
                    Math.min(w-1,Math.round(shape.hotX*picture)),Math.min(h-1,Math.round(shape.hotY*picture)));
        }
        if (locating) {
            android.graphics.Bitmap image;
            int hotX,hotY;
            if (shape==null) {
                image=android.graphics.Bitmap.createBitmap(Math.max(1,arrow.w()),Math.max(1,arrow.h()),android.graphics.Bitmap.Config.ARGB_8888);
                arrow.drawDefault(new android.graphics.Canvas(image));
                hotX=hotY=arrow.tip;
            } else {
                image=shape.bitmap;
                hotX=shape.hotX;
                hotY=shape.hotY;
            }
            float factor=Math.min(3f,512f/Math.max(image.getWidth(),image.getHeight()));
            int w=Math.max(1,Math.round(image.getWidth()*factor)), h=Math.max(1,Math.round(image.getHeight()*factor));
            shape=new CursorUpdates.Shape(android.graphics.Bitmap.createScaledBitmap(image,w,h,true),
                    Math.min(w-1,Math.round(hotX*factor)),Math.min(h-1,Math.round(hotY*factor)));
        }
        shownShape=shape;
        arrow.displayShape=shape;
        if(desktopInput!=null && view!=null) {
            android.view.PointerIcon icon = shape==null ? null : android.view.PointerIcon.create(shape.bitmap,
                    Math.max(0,Math.min(shape.hotX,shape.bitmap.getWidth()-1)),
                    Math.max(0,Math.min(shape.hotY,shape.bitmap.getHeight()-1)));
            view.setPointerIcon(icon);
            surface.setPointerIcon(icon);   // the picture's own surface is above it: that is where the mouse hovers
        }
        publishWindowCursor();
        arrow.invalidate();
        placeArrow();
    }

    private CursorUpdates.Shape publishedShape;
    private final android.graphics.Rect publishedBounds=new android.graphics.Rect();
    private void publishWindowCursor(){
        String key=getIntent().getStringExtra("xdesx_window");
        if(key==null || view==null || arrow==null || view.getWidth()<1 || viewers.get(hostId)!=this)return;
        view.getLocationOnScreen(pictureOrigin);
        android.graphics.Rect bounds=new android.graphics.Rect(pictureOrigin[0],pictureOrigin[1],
                pictureOrigin[0]+view.getWidth(),pictureOrigin[1]+view.getHeight());
        CursorUpdates.Shape shape=shownShape;
        if(shape==publishedShape && bounds.equals(publishedBounds))return;
        publishedShape=shape;publishedBounds.set(bounds);
        com.termux.x11.XdesxMacActivity.pictureCursor(key,shape==null?null:shape.bitmap,
                shape==null?0:shape.hotX,shape==null?0:shape.hotY,bounds);
    }
    private void placeArrow() {
        if (desktopInput!=null && !phonePointer) return;
        if (arrow == null || session == null || pointerX < 0 || view.getWidth() < 2) {
            logArrow("not drawn: arrow " + (arrow != null) + " view " + view.getWidth() + " at " + pointerX);
            return;
        }
        logArrow("at " + pointerX + "," + pointerY + " in " + view.getWidth() + "x" + view.getHeight() + "+" + view.getLeft() + "," + view.getTop());
        arrow.setVisibility(View.VISIBLE);
        // Placed by layout, not translation: the window's transparent region (the SurfaceView's hole, which also
        // made the system leave the whole window out of the composition) is gathered again only after a layout
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) arrow.getLayoutParams();
        CursorUpdates.Shape shape = shownShape;
        // shownShape is already in view pixels (including the hotspot)
        int w = shape == null ? arrow.w() : shape.bitmap.getWidth();
        int h = shape == null ? arrow.h() : shape.bitmap.getHeight();
        int left = Math.round(view.getLeft() + (float) pointerX * view.getWidth() / session.width - (shape == null ? arrow.tip : shape.hotX));
        int top = Math.round(view.getTop() + (float) pointerY * view.getHeight() / session.height - (shape == null ? arrow.tip : shape.hotY));
        if (lp.leftMargin != left || lp.topMargin != top || lp.width != w || lp.height != h) {
            lp.width = w;
            lp.height = h;
            lp.leftMargin = left;
            lp.topMargin = top;
            arrow.setLayoutParams(lp);
        }
    }

    /**
     * The same arrow as a Sill Mac's until it sends its own (MacActivity.defaultArrow): black, white edge, the Mac's
     * size (u: picture pixels per Mac pixel), its tip at (tip, tip).
     */
    private static final class ArrowView extends View {
        int tip;
        CursorUpdates.Shape shape,displayShape;
        private final android.graphics.Rect bounds = new android.graphics.Rect();
        private final android.graphics.Path path = new android.graphics.Path();
        private final android.graphics.Paint paint = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private float u;

        ArrowView(android.content.Context c, float u) {
            super(c);
            setScale(u);
        }

        void setScale(float u) {
            if (this.u == u) return;
            this.u = u;
            path.reset();
            tip = Math.round(1.5f * u);
            path.moveTo(1.5f * u, 1.5f * u);
            path.lineTo(1.5f * u, 19f * u);
            path.lineTo(5.8f * u, 15f * u);
            path.lineTo(8.8f * u, 22f * u);
            path.lineTo(11.6f * u, 20.8f * u);
            path.lineTo(8.7f * u, 14f * u);
            path.lineTo(14.5f * u, 14f * u);
            path.close();
            paint.setStrokeJoin(android.graphics.Paint.Join.ROUND);
            paint.setStrokeWidth(2f * u);
        }

        int w() { return Math.round(17 * u); }
        int h() { return Math.round(25 * u); }

        /**
         * The SurfaceView marks its whole area transparent for the composition; a view without a background gives
         * none of it back, so the window seemed empty and was left out: no arrow. Its own square is not transparent.
         */
        @Override public boolean gatherTransparentRegion(android.graphics.Region region) {
            if (region != null && getVisibility() == VISIBLE) {
                int[] at = new int[2];
                getLocationInWindow(at);
                region.op(at[0], at[1], at[0] + getWidth(), at[1] + getHeight(), android.graphics.Region.Op.DIFFERENCE);
            }
            return true;
        }

        @Override protected void onDraw(android.graphics.Canvas c) {
            if (displayShape != null) {
                bounds.set(0, 0, getWidth(), getHeight());
                c.drawBitmap(displayShape.bitmap, null, bounds, null);
                return;
            }
            drawDefault(c);
        }

        void drawDefault(android.graphics.Canvas c) {
            paint.setStyle(android.graphics.Paint.Style.STROKE);
            paint.setColor(Color.WHITE);
            c.drawPath(path, paint);
            paint.setStyle(android.graphics.Paint.Style.FILL);
            paint.setColor(Color.BLACK);
            c.drawPath(path, paint);
        }
    }

    public static void finishFor(String hostId) {
        ScreenShareActivity a = viewers.get(hostId);
        if (a != null && hostId.equals(a.hostId)) a.finish();
    }

    /** 正在连接, until the first picture. */
    private com.termux.x11.ConnectingCard connecting;
    private int stageShown;
    private final Runnable showStage = new Runnable() {
        @Override public void run() {
            ScreenShareSession s = session;
            com.termux.x11.ConnectingCard c = connecting;
            if (s == null || c == null) return;
            int now = s.stage;
            if (now != stageShown) {
                stageShown = now;
                int line = now == ScreenShareSession.STAGE_LOGIN ? R.string.xd_ss_stage_login
                    : now == ScreenShareSession.STAGE_MEDIA ? R.string.xd_ss_stage_media
                    : now == ScreenShareSession.STAGE_PICTURE ? R.string.xd_ss_stage_picture : R.string.xd_ss_stage_connect;
                c.step(getString(line));
            }
            ui.postDelayed(this, 250);
        }
    };

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        hostId = getIntent().getStringExtra(EXTRA_HOST);
        ScreenShareSession s = ScreenShareSession.forHost(hostId);
        if (hostId == null || s == null || !s.host.id.equals(hostId) || !s.alive()) {
            finish();
            return;
        }
        session = s;
        if (getIntent().getBooleanExtra("xdesx_input",false)) {
            desktopInput = new com.termux.x11.ScreenShareInput(hostId);
            devices = getSystemService(android.hardware.input.InputManager.class);
            if (devices != null) devices.registerInputDeviceListener(deviceListener, ui);
        }
        s.setMediaPaused(desktopInput!=null && desktopMediaPaused);
        ScreenShareActivity previous=viewers.put(hostId,this);
        if(previous!=null && previous!=this)previous.finish();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (desktopInput != null) com.termux.x11.MainActivity.captureKeyboard(getWindow()); // Alt+Tab is the Mac's
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        final int width = s.width, height = s.height;
        FrameLayout frame = new FrameLayout(this);
        frame.setBackgroundColor(Color.BLACK);
        view = new SurfaceView(this);
        frame.addView(view, new FrameLayout.LayoutParams(1, 1, Gravity.CENTER));
        // The picture's own surface for fingers, the size of the picture: the phone's gestures reach the Mac from
        // here (PictureTouch), with exactly the logic xdesx's own desktop uses.
        surface = new PictureSurface(this);
        frame.addView(surface, new FrameLayout.LayoutParams(1, 1, Gravity.CENTER));
        if (desktopInput != null) {
            pictureTuning = com.termux.x11.MotionTouches.tuning(view);
            picture = new io.github.n2ray.xdesx.input.PictureTouch(pictureTuning,
                    com.termux.x11.MotionTouches.scheduler(view), new io.github.n2ray.xdesx.input.PictureTouch.Sink() {
                public void position(float x, float y) { desktopInput.moveToFraction(x, y); }
                public void button(int button, boolean down) { desktopInput.button(button, down); }
                public void scroll(float dy, float dx) {
                    desktopInput.scrollFine(dy, dx, io.github.n2ray.xdesx.input.Input.WHEEL);
                }
            });
        }
        // The picture as large as it fits, in its own proportions on the panel: the window's size (B) may have another
        // shape than the output mode (P) when Android squeezes a display whose EDID millimetres are wrong (a 2560x1440
        // AOC given 2560x1508) and PanelFit is not on; the whole window is then mapped onto the whole mode, so the
        // picture is drawn that much narrower here and comes out right there (nx2android's external_aspect, owner
        // 22 November). With PanelFit the window is the panel's size and the factor is 1: never corrected twice.
        boolean desktop=getIntent().getBooleanExtra("xdesx_input",false);
        fitPicture=()->{
            int bw=frame.getWidth(),bh=frame.getHeight();
            if(bw<2 || bh<2)return;
            int[] output=ScreenShareSizing.output(getDisplay());
            double factor=!desktop && output!=null ? ((double)output[0]/output[1])/((double)bw/bh):1;
            if(factor<0.25 || factor>4)factor=1;
            double cw=s.pictureW()/factor;
            double k=Math.min(bw/cw,(double)bh/s.pictureH());
            int w=Math.max(1,(int)Math.round(cw*k)),h=Math.max(1,(int)Math.round(s.pictureH()*k));
            FrameLayout.LayoutParams lp=(FrameLayout.LayoutParams)view.getLayoutParams();
            if(lp.width!=w || lp.height!=h){
                view.setLayoutParams(new FrameLayout.LayoutParams(w,h,Gravity.CENTER));
                surface.setLayoutParams(new FrameLayout.LayoutParams(w,h,Gravity.CENTER));
            }
        };
        resizeMode=()->{
            if(isFinishing() || isDestroyed() || frame.getWidth()<64 || frame.getHeight()<64)return;
            // Each time the picture's bounds settle (into or out of fullscreen, another screen, a turn): that screen's
            // UI size and render % (ScreenShareSizing.window)
            com.termux.x11.XdesxApp app=(com.termux.x11.XdesxApp)getApplication();
            int[] px=app.macScreenPixels(getDisplay()!=null?getDisplay().getDisplayId():-1,frame.getWidth(),frame.getHeight());
            ScreenShareSizing next=ScreenShareSizing.window(px[0],px[1],app.desktopScale(),app.desktopRender());
            s.fitWindow(next); updateCursor();
            view.getHolder().setFixedSize(s.pictureW(),s.pictureH());
            fitPicture.run();
        };
        frame.addOnLayoutChangeListener((v,l,t,r,bottom,ol,ot,or,ob)->{
            fitPicture.run();
            boolean boundsChanged=(r-l)!=(or-ol) || (bottom-t)!=(ob-ot);
            if(boundsChanged) preferRate();
            if(boundsChanged && desktop && !s.host.fixed1080){
                ui.removeCallbacks(resizeMode);ui.postDelayed(resizeMode,450);
            }
        });
        view.getHolder().setFixedSize(width,height);
        view.getHolder().addCallback(this);
        view.addOnLayoutChangeListener((lv,l0,t0,r0,b0,l1,t1,r1,b1)->{ if (r0-l0!=r1-l1 || b0-t0!=b1-t1) updateCursor(); });
        // The Mac's own pointer size: its desktop is drawn this many screen pixels per Mac point (twice as many
        // with 大字's HiDPI, a third more with 适度放大), the picture as large as it fits
        android.util.DisplayMetrics dm = getResources().getDisplayMetrics();
        float u = Math.max(1f, Math.min((float) dm.widthPixels / s.sizing.desktopW, (float) dm.heightPixels / s.sizing.desktopH));
        arrow = new ArrowView(this, desktop ? desktopCursorScale() : u);
        arrow.setVisibility(View.INVISIBLE);
        frame.addView(arrow, new FrameLayout.LayoutParams(arrow.w(), arrow.h(), Gravity.TOP | Gravity.START));
        view.addOnLayoutChangeListener((v, l, t, r, bottom, ol, ot, or, ob) -> {placeArrow();publishWindowCursor();});
        // Black until the first picture (about ten seconds after the password): say what is going on
        if (!s.hadPicture()) showConnecting(frame);
        setContentView(frame);
        Log.i(ScreenShareSession.TAG, "SCREEN display=" + getDisplay().getDisplayId() + " picture=" + width + "x" + height);
    }

    private void showConnecting(FrameLayout frame) {
        if (connecting != null) return;
        connecting = new com.termux.x11.ConnectingCard(this, getDisplay(), getString(R.string.xd_ss_connecting, session.host.label()));
        frame.addView(connecting, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));
        stageShown = -1;
        showStage.run();
    }

    @Override public void reconnecting() {
        if (session != null && !isFinishing()) showConnecting((FrameLayout) view.getParent());
    }

    private static boolean desktopMediaPaused;
    private boolean pictureSurfaceReady;

    public static void setDesktopMediaPaused(boolean paused) {
        if (desktopMediaPaused==paused) return;
        desktopMediaPaused=paused;
        for (ScreenShareActivity a:viewers.values()) {
            if (a.desktopInput==null || a.session==null) continue;
            if (paused) { a.ui.removeCallbacks(a.endLocator); a.shake.reset(); a.setLocating(false); }
            a.session.setMediaPaused(paused);
            if (!a.pictureSurfaceReady) continue;
            if (paused) a.session.detach();
            else if (a.session.alive() && a.view.getHolder().getSurface().isValid())
                a.session.attach(a.view.getHolder().getSurface(),a);
        }
    }

    @Override public void surfaceCreated(SurfaceHolder h) {
        pictureSurfaceReady=true;
        if (desktopInput!=null && desktopMediaPaused) {
            if (session!=null && session.alive()) { session.setMediaPaused(true); session.detach(); }
            return;
        }
        preferRate();
        if (session != null && session.alive()) session.attach(h.getSurface(), this);
        else finish();
    }

    @Override public void surfaceChanged(SurfaceHolder h, int f, int w, int hh) { preferRate(); }

    @Override public void surfaceDestroyed(SurfaceHolder h) {
        pictureSurfaceReady=false;
        sampling = false;
        if (session != null && viewers.get(hostId)==this) session.detach();
    }

    @Override protected void onDestroy() {
        ui.removeCallbacks(checkRoute);
        forwarding = null;
        cursorWriter.shutdownNow();
        ui.removeCallbacks(showStage);
        if(resizeMode!=null)ui.removeCallbacks(resizeMode);
        if (devices != null) devices.unregisterInputDeviceListener(deviceListener);
        sampling = false;
        if (session != null && viewers.get(hostId)==this) session.detach();
        if(hostId!=null && viewers.remove(hostId,this))
            com.termux.x11.XdesxMacActivity.pictureCursor(getIntent().getStringExtra("xdesx_window"),null,0,0,new android.graphics.Rect());
        super.onDestroy();
    }

    @Override public void modeChanged(){
        if(view!=null && session!=null && fitPicture!=null){
            view.getHolder().setFixedSize(session.pictureW(),session.pictureH());
            fitPicture.run();
            updateCursor();
        }
    }

    @Override public void firstFrame(long ms) {
        if (connecting != null) {
            ui.removeCallbacks(showStage);
            ((android.view.ViewGroup) connecting.getParent()).removeView(connecting);
            connecting = null;
        }
        final ScreenShareSession s = session;
        if (s == null || !s.host.measure || sampling) return;
        // Test only: the time bar read off the picture, and the numbers of the 35 seconds from here
        s.resetStats();
        sampling = s.clockCalibrated;
        if (sampling) sample();
        ui.postDelayed(() -> { if (s == session) s.summary(); }, 35000);
    }

    /** Test only: reads the Mac's time bar (Marker.swift) off the picture, against the calibrated clock. */
    private void sample() {
        final ScreenShareSession s = session;
        if (!sampling || s == null || view.getWidth() < 1) return;
        final Bitmap bm = Bitmap.createBitmap(256, 144, Bitmap.Config.ARGB_8888);
        PixelCopy.request(view, bm, result -> {
            long done = System.nanoTime();
            if (sampling && result == PixelCopy.SUCCESS) {
                long bits = 0;
                for (int i = 0; i < 48; i++) bits = (bits << 1) | ((bm.getPixel(34 + 4 * i, 72) & 255) > 128 ? 1 : 0);
                long tick = (bits >> 8) & 0xffffffffL;
                if ((bits >>> 40) == 0xd3 && ((tick ^ (tick >> 8) ^ (tick >> 16) ^ (tick >> 24)) % 256) == (bits & 255)) {
                    long age = ((done - s.offsetNs) / 1000000 - tick) & 0xffffffffL;
                    if (age < 10000) s.addAge(age);
                }
            }
            bm.recycle();
            if (sampling) ui.postDelayed(this::sample, 100);
        }, ui);
    }
}
