package com.termux.x11;

import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;

/**
 * Reads physical mice and keyboards from /dev/input, found by capability, with hotplug. Devices are opened all the
 * time so the hotkey works, but events are only passed on while grabbed. Nothing is grabbed until asked for.
 */
final class EvdevReader extends Thread {
    interface Sink {
        void onForwarding(boolean on, int deviceCount);
        /** A device came or went while grabbed. */
        void onDeviceCount(int deviceCount, boolean removed);
        /** Physical Ctrl and Alt are up after a grab, see InputInjector.clearModifiers. */
        void onModifiersUp();
        default void onNativeMouseUsed() { }
        void onMove(int dx, int dy);
        void onWheel(int vertical, int horizontal);
        void onButton(int code, boolean down);
        void onKey(int code, int value);
        /** A key went down on a keyboard, which Android delivers by itself to the display with the focus. */
        void onKeyboardUsed();
        /**
         * Ctrl+Alt+G (GAMING.md): game passthrough on or off. Heard while nothing is grabbed too, since keyboards are
         * never grabbed; in passthrough Ctrl+Alt+M comes here as well, as a way out.
         */
        void onGameKey();
        /** Keyboards-only reader: Alt+Tab (1), Alt+Shift+Tab (-1), and Alt let go (0). */
        default void onSwitchKey(int step) { }
        /** Keyboards-only reader: left Alt went down or up, or its keyboard is gone. */
        default void onAlt(boolean down) { }
    }

    private static final String TAG = "XdesxInjector";
    private static final String DIR = "/dev/input";
    /** Events are the clock: a look at /dev/input at most this often, plus whenever a device goes. */
    private static final long RESCAN_MS = 10000;
    /** With no device to wait on, how often to look for one. */
    private static final int POLL_MS = 200;
    /** One less than the native poll's limit, for the wake pipe's fd. */
    private static final int MAX_DEVICES = 31, BUFFER_EVENTS = 256;
    private static final int REL_X = 0, REL_Y = 1, REL_HWHEEL = 6, REL_WHEEL = 8, SYN_REPORT = 0, SYN_DROPPED = 3;
    private static final int KEY_LEFTCTRL = 29, KEY_RIGHTCTRL = 97, KEY_LEFTALT = 56, KEY_RIGHTALT = 100, KEY_M = 50, KEY_G = 34,
        KEY_TAB = 15, KEY_LEFTSHIFT = 42, KEY_RIGHTSHIFT = 54;
    private static final int FIRST_BUTTON = 256;

    private final Sink sink;
    private final boolean mouseOnly;
    /** Opens no mouse, grabs nothing and only listens for Alt+Tab. */
    private final boolean switchOnly;
    private final HashSet<Integer> exclusive = new HashSet<>();
    private final HashMap<String, Integer> devices = new HashMap<>();
    /**
     * Keyboards and nothing else. They are never grabbed: Android knows each keyboard's layout and gives its keys to the
     * display with the focus, input method included. A key sent on by hand could only guess at the layout.
     */
    private final HashSet<Integer> keyboards = new HashSet<>();
    /** Devices whose event buffer overflowed: their events are dropped up to the next SYN_REPORT. */
    private final HashSet<Integer> dropping = new HashSet<>();
    // Written under the lock (setGrabbed), read without it on this thread for every event.
    private volatile boolean grabbed;
    private volatile boolean running = true;
    /** False while a Termux desktop is on the display: it reads the same mouse and keyboard through Android. */
    private volatile boolean hotkeyEnabled = true;
    /** Game passthrough (GAMING.md): nothing grabbed, the keys and the mouse are the app's; Ctrl+Alt+M leaves it too. */
    private volatile boolean gameMode;
    private long lastScan;
    /** Poll waits without a timeout; closing the write end wakes it for shutdown. */
    private ParcelFileDescriptor wakeRead, wakeWrite;
    private boolean leftCtrl, rightCtrl, leftAlt, rightAlt, leftShift, rightShift, swallowM, swallowG, waitingForModifiers;
    private int dx, dy, wheel, hwheel;

    EvdevReader(Sink sink) {
        this(sink, false);
    }

    EvdevReader(Sink sink, boolean mouseOnly) {
        this(sink, mouseOnly, false);
    }

    static EvdevReader switchKeys(Sink sink) {
        return new EvdevReader(sink, false, true);
    }

    private EvdevReader(Sink sink, boolean mouseOnly, boolean switchOnly) {
        super("xdesk-evdev");
        this.mouseOnly = mouseOnly;
        this.switchOnly = switchOnly;
        hotkeyEnabled = !mouseOnly;
        this.sink = sink;
        setDaemon(true);
    }

    void setHotkeyEnabled(boolean on) {
        hotkeyEnabled = on;
    }

    void setGameMode(boolean on) {
        gameMode = on;
    }

    boolean isGrabbed() {
        return grabbed;
    }

    void shutdown() {
        running = false;
        // A poll with no timeout is waiting: the write end closing wakes it
        closeQuietly(wakeWrite);
        wakeWrite = null;
    }

    private static void closeQuietly(ParcelFileDescriptor p) {
        if (p == null) return;
        try {
            p.close();
        } catch (IOException ignored) { }
    }

    /** Any thread: a phone button, or this thread for the hotkey. */
    synchronized void setGrabbed(boolean on) {
        // After shutdown the devices are closed, and nothing would ungrab them again
        if (!running || grabbed == on) return;
        grabbed = on;
        for (int fd : devices.values()) applyGrab(fd, on);
        sink.onForwarding(on, devices.size());
        if (on) {
            // The hotkey's own Ctrl and Alt must not reach the app, and modifiers are only cleared once both are up.
            waitingForModifiers = leftCtrl || rightCtrl || leftAlt || rightAlt;
            if (!waitingForModifiers) sink.onModifiersUp();
        } else {
            waitingForModifiers = false;
        }
    }

    /** Claim mice already present before moving the task. With no mouse, keep watching for hotplug. */
    synchronized boolean claimFullscreenMice() {
        if (new File(DIR).list() == null) return false;
        scan();
        setGrabbed(true);
        if (exclusive.size() == devices.size() - keyboards.size()) return true;
        setGrabbed(false);
        closeAll();
        return false;
    }

    // Already running: on failure keep the native route and its poll descriptors intact.
    synchronized boolean tryCastMouse() {
        if (!mouseOnly || !running || new File(DIR).list() == null) return false;
        scan();
        setGrabbed(true);
        if (exclusive.size() == devices.size() - keyboards.size()) return true;
        setGrabbed(false);
        return false;
    }

    private void applyGrab(int fd, boolean on) {
        if (keyboards.contains(fd)) return;
        int r = Evdev.grab(fd, on);
        if (mouseOnly) {
            if (on && r >= 0) exclusive.add(fd);
            else exclusive.remove(fd);
        }
        if (r < 0) Log.w(TAG, "grab " + on + " failed: " + r);
    }

    private synchronized void scan() {
        String[] names = new File(DIR).list();
        if (names == null) {
            Log.w(TAG, "cannot list " + DIR);
            return;
        }
        for (String n : names) {
            if (!n.startsWith("event") || devices.containsKey(n) || devices.size() >= MAX_DEVICES) continue;
            int fd = Evdev.open(DIR + "/" + n);
            if (fd < 0) continue; // creation can precede ueventd setting the node permissions
            // The phone's own touch screen, buttons and sensors have no capability that matches and stay untouched
            int capabilities = Evdev.capabilities(fd);
            if (capabilities == 0 || (switchOnly && capabilities != Evdev.CAP_KEYBOARD) || UhidKeyboard.owned(Evdev.name(fd))) {
                Evdev.close(fd);
                continue;
            }
            Log.i(TAG, "using " + n + ": " + Evdev.name(fd));
            devices.put(n, fd);
            if (capabilities == Evdev.CAP_KEYBOARD) keyboards.add(fd);
            if (grabbed) {
                applyGrab(fd, true);
                sink.onDeviceCount(devices.size(), false);
            }
        }
    }

    private synchronized void removeDevice(int fd) {
        String found = null;
        for (java.util.Map.Entry<String, Integer> e : devices.entrySet()) if (e.getValue() == fd) found = e.getKey();
        if (found != null) devices.remove(found);
        Evdev.close(fd);
        keyboards.remove(fd);
        exclusive.remove(fd);
        dropping.remove(fd);
        Log.i(TAG, "device gone: " + found);
        // Its keys will never report going up
        leftCtrl = rightCtrl = leftAlt = rightAlt = leftShift = rightShift = swallowM = swallowG = false;
        if (switchOnly) forgetSwitchKeys();
        if (waitingForModifiers) {
            waitingForModifiers = false;
            sink.onModifiersUp();
        }
        if (grabbed) sink.onDeviceCount(devices.size(), true);
    }

    /** The devices and, last, the wake fd: shutdown closes its write end, which ends a poll waiting for an event. */
    private synchronized int[] currentFds() {
        int n = devices.size();
        int[] fds = new int[n + 1];
        int i = 0;
        for (int fd : devices.values()) fds[i++] = fd;
        ParcelFileDescriptor r = wakeRead;
        fds[n] = r != null ? r.getFd() : -1;
        return fds;
    }

    private void openWake() {
        try {
            ParcelFileDescriptor[] p = ParcelFileDescriptor.createPipe();
            wakeRead = p[0];
            wakeWrite = p[1];
        } catch (IOException e) {
            Log.w(TAG, "no wake pipe", e);
        }
    }

    @Override public void run() {
        openWake();
        int watch = Evdev.watchDevices();
        try {
            loop(watch);
        } finally {
            Evdev.close(watch);
            closeAll();
        }
    }

    /** Ends the grab, so the devices go back to Android, and closes them. */
    synchronized void closeAll() {
        running = false;
        for (int fd : devices.values()) {
            if (grabbed) applyGrab(fd, false);
            Evdev.close(fd);
        }
        devices.clear();
        keyboards.clear();
        dropping.clear();
        grabbed = false;
        closeQuietly(wakeRead);
        closeQuietly(wakeWrite);
        wakeRead = wakeWrite = null;
    }

    private void loop(int watch) {
        int[] out = new int[BUFFER_EVENTS * Evdev.STRIDE];
        while (running) {
            long now = SystemClock.uptimeMillis();
            if (lastScan == 0 || now - lastScan >= RESCAN_MS) {
                lastScan = now;
                scan();
            }
            int[] fds = currentFds();
            if (fds.length == 1 && watch < 0) {
                // Nothing but the wake fd: look for a device now and then
                SystemClock.sleep(POLL_MS);
                lastScan = 0;
                continue;
            }
            boolean wake = fds[fds.length - 1] >= 0;
            // A long timeout while there is a wake fd: a mouse at 1000 Hz must not wake the thread every 200 ms, but a
            // device plugged in while the others are idle is still found within RESCAN_MS
            int count = Evdev.poll(fds, fds.length, out, wake ? (int) RESCAN_MS : POLL_MS, watch);
            if (count < 0) {
                // A read failed: look at the devices again, and do not spin on the same error
                lastScan = 0;
                SystemClock.sleep(POLL_MS);
                continue;
            }
            ArrayList<Integer> gone = null;
            for (int i = 0; i < count; i++) {
                int at = i * Evdev.STRIDE, type = out[at + 1], code = out[at + 2], value = out[at + 3];
                if (type == Evdev.DEVICES_CHANGED) { lastScan = 0; continue; }
                if (out[at] == fds.length - 1) return;  // the wake fd: shutdown
                if (type == Evdev.GONE) {
                    if (gone == null) gone = new ArrayList<>();
                    gone.add(fds[out[at]]);
                } else {
                    handle(fds[out[at]], type, code, value);
                }
            }
            if (gone != null) {
                for (int fd : gone) removeDevice(fd);
                lastScan = 0;  // a device went: look at what is there now
            }
        }
    }

    private boolean ctrl() {
        return leftCtrl || rightCtrl;
    }

    private boolean alt() {
        return leftAlt || rightAlt;
    }

    private void handle(int fd, int type, int code, int value) {
        if (mouseOnly) {
            if (!grabbed && type == Evdev.EV_REL && value != 0) sink.onNativeMouseUsed();
            synchronized (this) { if (grabbed && !keyboards.contains(fd) && !exclusive.contains(fd)) return; }
        }
        if (type == Evdev.EV_SYN && code == SYN_DROPPED) {
            dropped(fd);
            return;
        }
        if (!dropping.isEmpty() && dropping.contains(fd)) {
            if (type == Evdev.EV_SYN && code == SYN_REPORT) dropping.remove(fd);
            return;
        }
        if (type == Evdev.EV_KEY) {
            handleKey(fd, code, value);
        } else if (!grabbed) {
            return;
        } else if (type == Evdev.EV_REL) {
            if (code == REL_X) dx += value;
            else if (code == REL_Y) dy += value;
            else if (code == REL_WHEEL) wheel += value;
            else if (code == REL_HWHEEL) hwheel += value;
        } else if (type == Evdev.EV_SYN && code == SYN_REPORT) {
            if (dx != 0 || dy != 0) sink.onMove(dx, dy);
            if (wheel != 0 || hwheel != 0) sink.onWheel(wheel, hwheel);
            dx = dy = wheel = hwheel = 0;
        }
    }

    /**
     * The kernel's buffer for a device overflowed and events were lost, among them maybe the release of a key or
     * button: release everything held, forget the modifiers and drop the rest of the broken report.
     */
    private synchronized void dropped(int fd) {
        Log.w(TAG, "events lost on a device, releasing all keys and buttons");
        dropping.add(fd);
        dx = dy = wheel = hwheel = 0;
        leftCtrl = rightCtrl = leftAlt = rightAlt = leftShift = rightShift = swallowM = swallowG = false;
        if (switchOnly) forgetSwitchKeys();
        if (waitingForModifiers) {
            waitingForModifiers = false;
            sink.onModifiersUp();
        }
        // Like a device that went away, which releases everything held
        if (grabbed) sink.onDeviceCount(devices.size(), true);
    }

    private void forgetSwitchKeys() {
        sink.onSwitchKey(0);
        sink.onAlt(false);
    }

    private void handleKey(int fd, int code, int value) {
        boolean down = value != 0;
        boolean modifier = true;
        switch (code) {
            case KEY_LEFTCTRL: leftCtrl = down; break;
            case KEY_RIGHTCTRL: rightCtrl = down; break;
            case KEY_LEFTALT: leftAlt = down; break;
            case KEY_RIGHTALT: rightAlt = down; break;
            case KEY_LEFTSHIFT: leftShift = down; modifier = false; break;
            case KEY_RIGHTSHIFT: rightShift = down; modifier = false; break;
            default: modifier = false; break;
        }
        if (switchOnly) {
            if (code == KEY_LEFTALT && value != 2) sink.onAlt(down);
            if (code == KEY_TAB && value == 1 && leftAlt && !ctrl()) sink.onSwitchKey(leftShift || rightShift ? -1 : 1);
            else if (code == KEY_LEFTALT && !down) sink.onSwitchKey(0);
            return;
        }
        // Ctrl+Alt+M switches. While taking input nothing of it reaches the app. While giving input back, Ctrl and
        // Alt already went out before M showed what they were for: releaseAll lifts them, and the next take clears
        // what the app cached.
        // Ctrl+Alt+G: game passthrough (GAMING.md). In passthrough Ctrl+Alt+M leaves it as well, instead of grabbing
        // on its own. The game hears these keys too (keyboards are not grabbed): harmless
        if (hotkeyEnabled && (code == KEY_G || gameMode && code == KEY_M) && value == 1 && ctrl() && alt()) {
            if (code == KEY_G) swallowG = true;
            else swallowM = true;
            sink.onGameKey();
            return;
        }
        if (code == KEY_G && swallowG) {
            if (!down) swallowG = false;
            return;
        }
        if (!mouseOnly && hotkeyEnabled && code == KEY_M && value == 1 && ctrl() && alt()) {
            swallowM = true;
            setGrabbed(!grabbed);
            return;
        }
        if (code == KEY_M && swallowM) {
            if (!down) swallowM = false;
            return;
        }
        if (modifier && waitingForModifiers) {
            if (!ctrl() && !alt()) {
                waitingForModifiers = false;
                sink.onModifiersUp();
            }
            return;
        }
        if (!grabbed) return;
        if (keyboards.contains(fd)) {
            if (value == 1) sink.onKeyboardUsed();
            return;
        }
        if (code >= FIRST_BUTTON) {
            if (value != 2) sink.onButton(code, down);
        } else {
            sink.onKey(code, value);
        }
    }
}
