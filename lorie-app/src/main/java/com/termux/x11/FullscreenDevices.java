package com.termux.x11;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.hardware.input.InputManager;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;
import java.util.HashSet;
import java.util.Set;

/** Descriptor associations are system-wide. Only restore entries this session actually changed. */
final class FullscreenDevices implements InputManager.InputDeviceListener, DisplayManager.DisplayListener, AutoCloseable {
    private final DeviceRoutes devices = new DeviceRoutes();
    private final Map<String,String> initial;
    private final Map<String,String> returnDisplay = new HashMap<>();
    private final Method uniqueId, associatedId;
    private final InputManager inputs;
    private final DisplayManager displays;
    private final int displayId;
    private final InputAssociations routes;
    private final String target;
    private boolean closed;
    private String editorDisplay, loginDisplay, passthroughDisplay;
    private boolean editorLogin;

    synchronized boolean passthrough(int id) {
        try {
            Display d=id>=0?displays.getDisplay(id):null;
            if (closed || (id>=0 && d==null)) return false;
            passthroughDisplay=d==null?null:(String)uniqueId.invoke(d);
            for (int device:inputs.getInputDeviceIds()) route(device);
            return id<0 || passthroughDisplay!=null;
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w("XDesX","window passthrough association",e);
            return false;
        }
    }
    private final Map<String,String> assigned = new HashMap<>();

    // When the only keyboard goes to an Android window, the desktop display's configuration loses its keyboard, and
    // HyperOS plays a display transition over a screenshot that has the pointer in it: a second arrow, and a picture that
    // stands still under a drag. A silent keyboard of ours stays on the display for as long as the real one is there.
    private UhidKeyboard standIn;
    private int standInSource=-1;

    private void keepKeyboard(InputDevice source) {
        if (standInSource>=0) return;
        int id=standInSource=source.getId();
        new Thread(() -> {
            UhidKeyboard made=UhidKeyboard.window(source,displayId); // waits for Android to show it
            synchronized (this) {
                if (!closed && standInSource==id) standIn=made;
                else if (made!=null) made.close();
                if (made==null && standInSource==id) standInSource=-1; // tried again at the next device change
            }
        },"xdesx-keyboard-stand-in").start();
    }

    private void dropStandIn() {
        standInSource=-1;
        if (standIn!=null) standIn.close();
        standIn=null;
    }

    FullscreenDevices(int displayId) throws Exception {
        Context context = AppDisplay.shellContext();
        this.displayId = displayId;
        displays = context.getSystemService(DisplayManager.class);
        Display d = displays.getDisplay(displayId);
        if (d == null) throw new IllegalStateException("display removed");
        uniqueId = Display.class.getMethod("getUniqueId");
        associatedId = InputDevice.class.getMethod("getAssociatedDisplayId");
        target = (String) uniqueId.invoke(d);
        if (target == null || target.isEmpty()) throw new IllegalStateException("missing display unique ID");
        inputs = context.getSystemService(InputManager.class);
        routes = InputAssociations.descriptors(inputs);
        initial = associations();
        discardStaleRoutes();
        Handler handler = new Handler(Looper.getMainLooper());
        inputs.registerInputDeviceListener(this, handler);
        try {
            displays.registerDisplayListener(this, handler);
            if (displays.getDisplay(displayId) == null) throw new IllegalStateException("display removed");
            for (int id : inputs.getInputDeviceIds()) route(id);
        } catch (Exception e) {
            close();
            throw e;
        }
    }

    private static Map<String,String> associations() {
        String[] output = InjectorService.exec(3000, "/system/bin/dumpsys", "input");
        if (output[0] != null || !output[1].contains("Input Reader State"))
            throw new IllegalStateException("cannot read previous input routes");
        return DeviceRoutes.parse(output[1]);
    }

    // A killed session has no close callback. Never save a dead xdesx display as
    // the original owner, even if its keyboard is absent at desktop startup.
    private void discardStaleRoutes() {
        if (initial.isEmpty()) return;
        Set<String> live = new HashSet<>();
        try {
            for (Display d : displays.getDisplays()) {
                String id = (String) uniqueId.invoke(d);
                if (id == null || id.isEmpty()) return;
                live.add(id);
            }
            if (!live.contains(target)) return;
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w("XDesX", "read live displays", e);
            return;
        }
        initial.entrySet().removeIf(entry -> {
            if (!DeviceRoutes.stale(entry.getValue(), live)) return false;
            try { routes.remove(entry.getKey()); }
            catch (ReflectiveOperationException | RuntimeException e) {
                Log.w("XDesX", "remove expired input route", e);
            }
            return true;
        });
    }

    synchronized void phoneLogin(boolean active) {
        if (closed) return;
        try {
            String next=active?(String)uniqueId.invoke(displays.getDisplay(Display.DEFAULT_DISPLAY)):null;
            if (java.util.Objects.equals(next,loginDisplay)) return;
            loginDisplay=next;
            for (int device:inputs.getInputDeviceIds()) route(device);
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w("XDesX","login keyboard association",e);
        }
    }

    void keyboardEditor(int id) { keyboardEditor(id,false); }

    synchronized void keyboardEditor(int id,boolean login) {
        if (closed) return;
        Display editor=id>0?displays.getDisplay(id):null;
        try {
            String next=editor==null?null:(String)uniqueId.invoke(editor);
            boolean nextLogin=login && next!=null;
            if (java.util.Objects.equals(next,editorDisplay) && nextLogin==editorLogin) return;
            editorDisplay=next;
            editorLogin=nextLogin;
            for (int device:inputs.getInputDeviceIds()) route(device);
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w("XDesX","window keyboard association",e);
        }
    }

    private synchronized void route(int id) throws ReflectiveOperationException {
        if (closed) return;
        InputDevice d = inputs.getInputDevice(id);
        if (d == null || !d.isExternal() || d.isVirtual() ||
            !(d.supportsSource(InputDevice.SOURCE_MOUSE) || d.supportsSource(InputDevice.SOURCE_MOUSE_RELATIVE) ||
              d.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC)) return;
        String descriptor = d.getDescriptor();
        if (descriptor == null || UhidKeyboard.owned(d.getName())) return;
        devices.connected(id, descriptor);
        // Keep composite pointers on HDMI except while the focused Mac editor needs
        // the whole descriptor. Android cannot split the keys off the pointer.
        boolean keyboard = d.getKeyboardType()==InputDevice.KEYBOARD_TYPE_ALPHABETIC &&
                (editorLogin || (!d.supportsSource(InputDevice.SOURCE_MOUSE) &&
                !d.supportsSource(InputDevice.SOURCE_MOUSE_RELATIVE) && !d.supportsSource(InputDevice.SOURCE_TOUCHPAD)));
        if (keyboard) keepKeyboard(d);
        String destination = keyboard && editorDisplay!=null ? editorDisplay : target;
        if (passthroughDisplay!=null && !DesktopMouse.ours(d))
            destination=passthroughDisplay;
        // Android associates an entire descriptor, including the pointer on a combined keyboard.
        if (loginDisplay!=null && d.getKeyboardType()==InputDevice.KEYBOARD_TYPE_ALPHABETIC)
            destination=loginDisplay;
        if (destination.equals(assigned.getOrDefault(descriptor,initial.get(descriptor)))) return;
        if (!assigned.containsKey(descriptor)) {
            int beforeId = (int) associatedId.invoke(d);
            Display before = displays.getDisplay(beforeId >= 0 ? beforeId : Display.DEFAULT_DISPLAY);
            if (before == null) before = displays.getDisplay(Display.DEFAULT_DISPLAY);
            if (before != null) returnDisplay.put(descriptor, (String) uniqueId.invoke(before));
        }
        routes.route(descriptor, destination);
        assigned.put(descriptor,destination);
    }

    public void onInputDeviceAdded(int id) { onInputDeviceChanged(id); }
    public void onInputDeviceChanged(int id) {
        try { route(id); }
        catch (ReflectiveOperationException | RuntimeException e) { Log.w("XDesX", "route input device", e); }
    }
    public synchronized void onInputDeviceRemoved(int id) {
        if (closed) return;
        String descriptor = devices.disconnected(id);
        if (descriptor != null && assigned.containsKey(descriptor)) {
            // Read the global table off the input listener thread, never on a key event.
            new Thread(() -> restoreDisconnected(descriptor), "xdesx-input-release").start();
        }
        if (id != standInSource) return;
        dropStandIn();
        for (int other:inputs.getInputDeviceIds()) onInputDeviceChanged(other); // another keyboard may still be there
    }

    private void restoreDisconnected(String descriptor) {
        Map<String,String> current;
        try { current = associations(); }
        catch (RuntimeException e) { Log.w("XDesX", "read disconnected input route", e); return; }
        synchronized (this) {
            if (closed || devices.connected(descriptor) || !assigned.containsKey(descriptor)) return;
            String owner = current.get(descriptor);
            if (assigned.get(descriptor).equals(owner)) {
                try { restore(descriptor, false); }
                catch (ReflectiveOperationException | RuntimeException e) {
                    Log.w("XDesX", "restore disconnected input device", e);
                    return;
                }
            } else if (owner == null) initial.remove(descriptor);
            else initial.put(descriptor, owner);
            assigned.remove(descriptor);
            returnDisplay.remove(descriptor);
        }
    }

    public void onDisplayAdded(int id) { }
    public void onDisplayChanged(int id) { }
    public void onDisplayRemoved(int id) { if (id == displayId) close(); }

    private void awaitViewport(String descriptor, String original) throws ReflectiveOperationException {
        long end = android.os.SystemClock.uptimeMillis() + 250;
        do {
            InputDevice d = null;
            for (int id : inputs.getInputDeviceIds()) {
                InputDevice candidate = inputs.getInputDevice(id);
                if (candidate != null && descriptor.equals(candidate.getDescriptor())) { d = candidate; break; }
            }
            if (d == null) return;
            Display routed = displays.getDisplay((int) associatedId.invoke(d));
            if (routed != null && original.equals(uniqueId.invoke(routed))) return;
            android.os.SystemClock.sleep(10);
        } while (android.os.SystemClock.uptimeMillis() < end);
    }

    @Override public synchronized void close() {
        if (closed) return;
        closed = true;
        dropStandIn();
        inputs.unregisterInputDeviceListener(this);
        displays.unregisterDisplayListener(this);
        Map<String,String> current=null;
        try { current=associations(); } catch(RuntimeException e) { Log.w("XDesX","read routes on exit",e); }
        for (Map.Entry<String,String> entry : assigned.entrySet()) {
            if (current != null && !entry.getValue().equals(current.get(entry.getKey()))) continue;
            try { restore(entry.getKey(), devices.connected(entry.getKey())); }
            catch (ReflectiveOperationException | RuntimeException e) { Log.w("XDesX", "restore input device", e); }
        }
        assigned.clear();
    }

    private void restore(String descriptor, boolean connected) throws ReflectiveOperationException {
        String old = initial.get(descriptor);
        if (old != null) {
            routes.route(descriptor, old);
            return;
        }
        try {
            // Only a connected device can retain a cached viewport.
            String original = returnDisplay.get(descriptor);
            if (connected && original != null) {
                routes.route(descriptor, original);
                awaitViewport(descriptor, original);
            }
        } finally {
            routes.remove(descriptor);
        }
    }
}
