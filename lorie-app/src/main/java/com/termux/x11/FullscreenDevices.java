package com.termux.x11;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.hardware.input.InputManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Descriptor associations are system-wide. Only restore entries this session actually changed. */
final class FullscreenDevices implements InputManager.InputDeviceListener, DisplayManager.DisplayListener, AutoCloseable {
    private static final Pattern ENTRY = Pattern.compile("(?m)^\\s*descriptor: (\\S+)\\s+uniqueId: (\\S+)");
    private final Map<String,String> previous = new HashMap<>();
    private final Map<String,String> initial;
    private final Map<String,String> returnDisplay = new HashMap<>();
    private final Method uniqueId, associatedId;
    private final InputManager inputs;
    private final DisplayManager displays;
    private final int displayId;
    private final Object service;
    private final Method add, remove;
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
        Class<?> api = Class.forName("android.hardware.input.IInputManager");
        Object binder = Class.forName("android.os.ServiceManager").getMethod("getService", String.class).invoke(null, "input");
        service = Class.forName(api.getName() + "$Stub").getMethod("asInterface", IBinder.class).invoke(null, binder);
        add = api.getMethod("addUniqueIdAssociationByDescriptor", String.class, String.class);
        remove = api.getMethod("removeUniqueIdAssociationByDescriptor", String.class);
        initial = associations();
        inputs = context.getSystemService(InputManager.class);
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
        Matcher matches = ENTRY.matcher(output[1]);
        Map<String,String> routes = new HashMap<>();
        while (matches.find()) routes.put(matches.group(1), matches.group(2));
        return routes;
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
        if (!previous.containsKey(descriptor)) {
            int beforeId = (int) associatedId.invoke(d);
            Display before = displays.getDisplay(beforeId >= 0 ? beforeId : Display.DEFAULT_DISPLAY);
            if (before != null) returnDisplay.put(descriptor, (String) uniqueId.invoke(before));
        }
        add.invoke(service, descriptor, destination);
        if (!previous.containsKey(descriptor)) previous.put(descriptor, initial.get(descriptor));
        assigned.put(descriptor,destination);
    }

    public void onInputDeviceAdded(int id) { onInputDeviceChanged(id); }
    public void onInputDeviceChanged(int id) {
        try { route(id); }
        catch (ReflectiveOperationException | RuntimeException e) { Log.w("XDesX", "route input device", e); }
    }
    public synchronized void onInputDeviceRemoved(int id) {
        if (closed || id!=standInSource) return;
        dropStandIn();
        for (int other:inputs.getInputDeviceIds()) onInputDeviceChanged(other); // another keyboard may still be there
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
        for (Map.Entry<String,String> old : previous.entrySet()) {
            if(current!=null && !java.util.Objects.equals(assigned.get(old.getKey()),current.get(old.getKey()))) continue;
            try {
                if (old.getValue() == null) {
                    // Some InputReader versions retain the last viewport after removing the mapping.
                    // Deliver the former viewport first, then remove the system-wide override.
                    String original = returnDisplay.get(old.getKey());
                    try {
                        if (original != null) {
                            add.invoke(service, old.getKey(), original);
                            awaitViewport(old.getKey(), original);
                        }
                    } finally {
                        remove.invoke(service, old.getKey());
                    }
                }
                else add.invoke(service, old.getKey(), old.getValue());
            } catch (ReflectiveOperationException | RuntimeException e) { Log.w("XDesX", "restore input device", e); }
        }
        previous.clear();
    }
}
