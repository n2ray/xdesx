// Copyright 2016 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

package com.termux.x11.input;

import static android.view.KeyEvent.*;
import static android.view.MotionEvent.*;
import static androidx.core.math.MathUtils.clamp;
import static com.termux.x11.input.InputStub.*;
import static java.nio.charset.StandardCharsets.UTF_8;

import android.graphics.PointF;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import com.termux.x11.MainActivity;

import java.util.List;
import java.util.Set;
import java.util.Map;
import java.util.TreeMap;
import java.util.TreeSet;

/**
 * A set of functions to send users' activities, which are represented by Android classes, to
 * remote host machine. This class uses a {@link InputStub} to do the real injections.
 */
public final class InputEventSender {
    private static final int XI_TouchBegin = 18;
    private static final int XI_TouchUpdate = 19;
    private static final int XI_TouchEnd = 20;

    private static final Set<Integer> TOUCH_NAV_KEYCODES = Set.of(
        KEYCODE_BACK,
        KEYCODE_HOME,
        KEYCODE_APP_SWITCH
    );

    private final MainActivity mActivity;
    private final InputStub mInjector;
    private final float[] mappedPoint = new float[2];

    public boolean tapToMove = false;
    public boolean preferScancodes = false;
    public boolean pointerCapture = false;
    public boolean scaleTouchpad = false;
    public float capturedPointerSpeedFactor = 100;
    public boolean dexMetaKeyCapture = false;
    public boolean pauseKeyInterceptingWithEsc = false;
    public boolean stylusIsMouse = false;
    public boolean stylusButtonContactModifierMode = false;

    /** Set of pressed keys for which we've sent TextEvent. */
    private final TreeSet<Integer> mPressedTextKeys;
    /** Keys X holds down from here: Android key code to the scan code its press went out with (0 for none). */
    private final TreeMap<Integer, Integer> mPressedKeys;

    /** Last Caps/Num/Scroll Lock state sent to the host, or -1 if none has been sent yet. */
    private int mLockKeysState = -1;

    public InputEventSender(MainActivity activity, InputStub injector) {
        if (injector == null)
            throw new NullPointerException();
        mActivity = activity;
        mInjector = injector;
        mPressedTextKeys = new TreeSet<>();
        mPressedKeys = new TreeMap<>();
    }

    private static final int[][] MODIFIER_KEYS = {
        {META_SHIFT_ON, KEYCODE_SHIFT_LEFT, KEYCODE_SHIFT_RIGHT},
        {META_CTRL_ON, KEYCODE_CTRL_LEFT, KEYCODE_CTRL_RIGHT},
        {META_ALT_ON, KEYCODE_ALT_LEFT, KEYCODE_ALT_RIGHT},
        {META_META_ON, KEYCODE_META_LEFT, KEYCODE_META_RIGHT},
    };

    /**
     * Releases modifier keys that are tracked as pressed in mPressedKeys but are absent from
     * the incoming event's metaState. Call this at the start of real (non-synthetic) event
     * handling to clear modifiers that were "stuck" because their key-up events were swallowed
     * by the system (e.g. after Alt+Tab app switching). Synthetic events and extra-key-bar events
     * arrive with deviceId < 0 and must be filtered by the caller before invoking this method.
     *
     * Entries are removed from mPressedKeys before the corresponding sendKeyEvent call to prevent
     * re-entrant invocations from attempting a double-release.
     */
    public void releaseStuckModifiers(int eventMetaState) {
        for (int[] mod : MODIFIER_KEYS) {
            if ((eventMetaState & mod[0]) == 0) {
                for (int i = 1; i < mod.length; i++) {
                    Integer scancode = mPressedKeys.remove(mod[i]);
                    if (scancode != null)
                        mInjector.sendKeyEvent(scancode, mod[i], false);
                }
            }
        }
    }

    private boolean altFromMouse;

    /** Left Alt is down on a hardware keyboard, as the injector's keyboard reader hears it (XdesxActivity). */
    public static volatile boolean altHeld;
    /** X has left Alt down from the keyboard itself (DesktopInput.capturedKey). UI thread. */
    public static boolean altInX;

    /** The event's modifiers and altHeld: on HyperOS the modifiers alone did not start a drag (beta.22). */
    public static int mouseMeta(MotionEvent event) {
        return event.getMetaState() | (altHeld ? META_ALT_ON | META_ALT_LEFT_ON : 0);
    }

    /**
     * With an Android window focused the keyboard goes to that window's display and X never hears Alt, so Alt+drag did
     * nothing. The mouse still comes here, with the modifiers held (mouseMeta): X gets Alt for as long as a button is down.
     * Left Alt only, the right one is AltGr on many layouts.
     * Not while X hears the keyboard itself (altInX): the release after the first drag would lift an Alt still held.
     */
    public void syncMouseAlt(MotionEvent event, int metaState) {
        int action = event.getActionMasked();
        // ACTION_BUTTON_RELEASE comes before ACTION_UP, so the button is up in X by now
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            Integer scancode = altFromMouse ? mPressedKeys.remove(KEYCODE_ALT_LEFT) : null;
            altFromMouse = false;
            if (scancode != null)
                mInjector.sendKeyEvent(scancode, KEYCODE_ALT_LEFT, false);
        } else if (!altInX && event.getButtonState() != 0 && (metaState & META_ALT_LEFT_ON) != 0
                && (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_BUTTON_PRESS) && !mPressedKeys.containsKey(KEYCODE_ALT_LEFT)) {
            altFromMouse = true;
            android.util.Log.i("Xdesx", "Alt for a mouse button, from the " + ((event.getMetaState() & META_ALT_LEFT_ON) != 0 ? "event" : "keyboard reader"));
            mPressedKeys.put(KEYCODE_ALT_LEFT, 56);
            mInjector.sendKeyEvent(56, KEYCODE_ALT_LEFT, true);
        }
    }

    /**
     * Mirrors Android's current Caps/Num/Scroll Lock state onto the host, e.g. after regaining
     * focus with the state possibly having changed while backgrounded. Every KeyEvent and
     * MotionEvent carries the current state in its metaState regardless of which key or pointer
     * action it represents, so callers can just forward it on every real (non-synthetic) event;
     * this only actually notifies the host when the state actually changed.
     */
    public void syncLockKeysState(int eventMetaState) {
        int state = (((eventMetaState & META_CAPS_LOCK_ON) != 0) ? 1 : 0)
                | (((eventMetaState & META_NUM_LOCK_ON) != 0) ? 2 : 0)
                | (((eventMetaState & META_SCROLL_LOCK_ON) != 0) ? 4 : 0);
        if (state != mLockKeysState) {
            mLockKeysState = state;
            mInjector.sendLockKeysState(state);
        }
    }

    /** Lets go of every key X still holds from here, e.g. when the window loses focus. Each release goes out with its
     *  press's scan code: a release X maps to another key leaves the key down, auto-repeating. */
    public void releaseAllKeys() {
        mPressedTextKeys.clear();
        for (Map.Entry<Integer, Integer> key; (key = mPressedKeys.pollFirstEntry()) != null; )
            mInjector.sendKeyEvent(key.getValue(), key.getKey(), false);
    }

    private static final List<Integer> buttons = List.of(BUTTON_UNDEFINED, BUTTON_LEFT, BUTTON_MIDDLE, BUTTON_RIGHT);
    public void sendMouseEvent(PointF pos, int button, boolean down, boolean relative) {
        if (!buttons.contains(button))
            return;
        mInjector.sendMouseEvent(pos != null ? (int) pos.x : 0, pos != null ? (int) pos.y : 0, button, down, relative);
    }

    public void sendStylusEvent(float x, float y, int pressure, int tiltX, int tiltY, int orientation, int buttons, boolean eraser, boolean mouse) {
        mInjector.sendStylusEvent(x, y, pressure, tiltX, tiltY, orientation, buttons, eraser, mouse);
    }

    public void sendMouseDown(int button, boolean relative) {
        if (!buttons.contains(button)) 
            return;
        mInjector.sendMouseEvent(0, 0, button, true, relative);
    }

    public void sendMouseUp(int button, boolean relative) {
        if (!buttons.contains(button))
            return;
        mInjector.sendMouseEvent(0, 0, button, false, relative);
    }

    public void sendMouseClick(int button, boolean relative) {
        if (!buttons.contains(button))
            return;
        mInjector.sendMouseEvent(0, 0, button, true, relative);
        mInjector.sendMouseEvent(0, 0, button, false, relative);
    }

    public void sendCursorMove(float x, float y, boolean relative) {
        mInjector.sendMouseEvent(x, y, BUTTON_UNDEFINED, false, relative);
    }

    public void sendMouseWheelEvent(float distanceX, float distanceY) {
        mInjector.sendMouseWheelEvent(distanceX, distanceY);
    }

    private final boolean[] pointers = new boolean[32];

    private void releaseMissingPointers(MotionEvent event) {
        for (int id = 0; id < pointers.length; id++) {
            if (pointers[id] && (event == null || event.findPointerIndex(id) == -1)) {
                pointers[id] = false;
                mInjector.sendTouchEvent(XI_TouchEnd, id, 0, 0);
            }
        }
    }

    /**
     * Extracts the touch point data from a MotionEvent, converts each point into a marshallable
     * object and passes the set of points to the JNI layer to be transmitted to the remote host.
     *
     * @param event The event to send to the remote host for injection.  NOTE: This object must be
     *              updated to represent the remote machine's coordinate system before calling this
     *              function.
     */
    public void sendTouchEvent(MotionEvent event, RenderData renderData) {
        int action = event.getActionMasked();
        releaseMissingPointers(action == MotionEvent.ACTION_DOWN || action == ACTION_CANCEL ? null : event);
        if (action == ACTION_CANCEL)
            return;

        if (action == ACTION_MOVE || action == ACTION_HOVER_MOVE || action == ACTION_HOVER_ENTER || action == ACTION_HOVER_EXIT) {
            int pointerCount = event.getPointerCount();

            int historySize = event.getHistorySize();
            for (int h = 0; h <= historySize; h++) {
                for (int p = 0; p < pointerCount; p++) {
                    float eventX = h < historySize ? event.getHistoricalX(p, h) : event.getX(p);
                    float eventY = h < historySize ? event.getHistoricalY(p, h) : event.getY(p);
                    renderData.mapScreenPoint(eventX, eventY, mappedPoint);
                    int x = clamp((int) mappedPoint[0], 0, renderData.screenWidth);
                    int y = clamp((int) mappedPoint[1], 0, renderData.screenHeight);
                    pointers[event.getPointerId(p)] = true;
                    mInjector.sendTouchEvent(XI_TouchUpdate, event.getPointerId(p), x, y);
                }
            }
        } else {
            // For all other events, we only want to grab the current/active pointer.  The event
            // contains a list of every active pointer but passing all of of these to the host can
            // cause confusion on the remote OS side and result in broken touch gestures.
            int activePointerIndex = event.getActionIndex();
            int id = event.getPointerId(activePointerIndex);
            renderData.mapScreenPoint(event.getX(activePointerIndex), event.getY(activePointerIndex), mappedPoint);
            int x =  clamp((int) mappedPoint[0], 0, renderData.screenWidth);
            int y =  clamp((int) mappedPoint[1], 0, renderData.screenHeight);
            int a = (action == MotionEvent.ACTION_DOWN || action == ACTION_POINTER_DOWN) ? XI_TouchBegin : XI_TouchEnd;
            if (a == XI_TouchEnd)
                mInjector.sendTouchEvent(XI_TouchUpdate, id, x, y);
            pointers[id] = a == XI_TouchBegin;
            mInjector.sendTouchEvent(a, id, x, y);
        }
    }

    /**
     * Converts the {@link KeyEvent} into low-level events and sends them to the host as either
     * key-events or text-events. This contains some logic for handling some special keys, and
     * avoids sending a key-up event for a key that was previously injected as a text-event.
     */
    public boolean sendKeyEvent(KeyEvent e) {
        int keyCode = e.getKeyCode();
        boolean pressed = e.getAction() == KeyEvent.ACTION_DOWN;

        if (e.getDeviceId() >= 0)
            syncLockKeysState(e.getMetaState());

        if ((e.getFlags() & KeyEvent.FLAG_CANCELED) == KeyEvent.FLAG_CANCELED) {
            // Never the event itself: ACTION_MULTIPLE carries the typed characters
            android.util.Log.d("KeyEvent", "We've got key event with FLAG_CANCELED, it will not be consumed. action="
                    + e.getAction() + " keyCode=" + e.getKeyCode() + " flags=" + e.getFlags());
            // Android cancels a key held while the window loses focus. Its press reached X, so X still needs the
            // release, or the key stays down there and auto-repeats.
            if (e.getAction() == KeyEvent.ACTION_UP) {
                mPressedTextKeys.remove(keyCode);
                Integer scancode = mPressedKeys.remove(keyCode);
                if (scancode != null)
                    mInjector.sendKeyEvent(scancode, keyCode, false);
            }
            return true;
        }

        if (shouldBlockKeyEvent(e))
            return true;

        // Events received from software keyboards generate TextEvent in two
        // cases:
        //   1. This is an ACTION_MULTIPLE event.
        //   2. Ctrl, Alt and Meta are not pressed.
        // This ensures that on-screen keyboard always injects input that
        // correspond to what user sees on the screen, while physical keyboard
        // acts as if it is connected to the remote host.
        if (e.getAction() == ACTION_MULTIPLE) {
            if (e.getCharacters() != null)
                mInjector.sendTextEvent(e.getCharacters().getBytes(UTF_8));
            else if (e.getUnicodeChar() != 0)
                mInjector.sendTextEvent(String.valueOf((char)e.getUnicodeChar()).getBytes(UTF_8));
            return true;
        }

        boolean no_modifiers = (!e.isAltPressed() && !e.isCtrlPressed() && !e.isMetaPressed())
                || ((e.getMetaState() & META_ALT_RIGHT_ON) != 0 && (e.getCharacters() != null || e.getUnicodeChar() != 0)); // For layouts with AltGr
        // For Enter getUnicodeChar() returns 10 (line feed), but we still
        // want to send it as KeyEvent.
        char unicode = keyCode != KEYCODE_ENTER ? (char) e.getUnicodeChar() : 0;
        // Game passthrough: real key presses, held until released. As text, a held letter reaches X as a press and a
        // release per Android key repeat: a player holding W moved a step.
        boolean scancodes = preferScancodes || mActivity.linuxGameCapture();
        int scancode = (scancodes || !no_modifiers) ? e.getScanCode(): 0;

        if (!scancodes) {
            if (pressed && unicode != 0 && no_modifiers) {
                mPressedTextKeys.add(keyCode);
                if ((e.getMetaState() & META_ALT_RIGHT_ON) != 0)
                    mInjector.sendKeyEvent(0, KEYCODE_ALT_RIGHT, false); // For layouts with AltGr

                mInjector.sendTextEvent(String.valueOf(unicode).getBytes(UTF_8));

                if ((e.getMetaState() & META_ALT_RIGHT_ON) != 0)
                    mInjector.sendKeyEvent(0, KEYCODE_ALT_RIGHT, true); // For layouts with AltGr
                return true;
            }

            if (!pressed && mPressedTextKeys.contains(keyCode)) {
                mPressedTextKeys.remove(keyCode);
                return true;
            }
        }

        // KEYCODE_AT, KEYCODE_POUND, KEYCODE_STAR and KEYCODE_PLUS are
        // deprecated, but they still need to be here for older devices and
        // third-party keyboards that may still generate these events. See
        // https://source.android.com/devices/input/keyboard-devices.html#legacy-unsupported-keys
        char[][] chars = {
                { KEYCODE_AT, '@', KEYCODE_2 },
                { KEYCODE_POUND, '#', KEYCODE_3 },
                { KEYCODE_STAR, '*', KEYCODE_8 },
                { KEYCODE_PLUS, '+', KEYCODE_EQUALS }
        };

        for (char[] i: chars) {
            if (e.getKeyCode() != i[0])
                continue;

            if ((e.getCharacters() != null && String.valueOf(i[1]).contentEquals(e.getCharacters()))
                    || e.getUnicodeChar() == i[1]) {
                mInjector.sendKeyEvent(0, KEYCODE_SHIFT_LEFT, pressed);
                mInjector.sendKeyEvent(0, i[2], pressed);
                return true;
            }
        }

        // Ignoring Android's autorepeat.
        // But some weird IMEs (or firmwares) send first event with repeatCount=1 (not 0)
        // Probably related to preceding event with FLAG_CANCELLED flag
        if (e.getRepeatCount() > 0 && mPressedKeys.containsKey(keyCode))
            return true;

        if (pressed)
            mPressedKeys.put(keyCode, scancode);
        else
            mPressedKeys.remove(keyCode);

        // Not in game passthrough: games use Esc, and the pointer would stay free until the window lost focus
        if (keyCode == KEYCODE_ESCAPE && !pressed && e.hasNoModifiers() && !mActivity.linuxGameCapture())
            mActivity.setCapturingEnabled(false);

        // We try to send all other key codes to the host directly.
        return mInjector.sendKeyEvent(scancode, keyCode, pressed);
    }

    // Some touchpanel/touchpad hardware occasionally reports spurious key
    // events (e.g. unexpected function keys) alongside its normal touch
    // input, likely due to a firmware or driver quirk in the underlying
    // input device. Filter these out to avoid having them misinterpreted
    // as real keyboard input.
    private boolean shouldBlockKeyEvent(KeyEvent event) {
        InputDevice device = event.getDevice();
        int sources = device != null ? device.getSources() : 0;
        return (sources & InputDevice.SOURCE_KEYBOARD) != 0
                && (sources & (InputDevice.SOURCE_TOUCHSCREEN | InputDevice.SOURCE_TOUCHPAD)) != 0
                && (sources & InputDevice.SOURCE_STYLUS) == 0
                && !TOUCH_NAV_KEYCODES.contains(event.getKeyCode());
    }
}
