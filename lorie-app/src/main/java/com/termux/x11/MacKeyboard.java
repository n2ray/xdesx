// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.os.RemoteException;
import android.os.SystemClock;
import android.util.Log;
import io.github.n2ray.xdesx.input.CapturedKeys;
import java.io.File;
import java.util.HashMap;
import java.util.HashSet;

/** Shell-side exclusive access, limited to external keyboard event nodes. Closing the fd returns it to Android. */
final class MacKeyboard extends Thread {
    private final IMacKeyboard target;
    private final HashMap<String, Integer> devices = new HashMap<>();
    private final HashMap<Integer, String> names = new HashMap<>();
    private final HashSet<Integer> dropped = new HashSet<>();
    private final CapturedKeys held = new CapturedKeys();
    private volatile boolean active = true;
    /** Open, not grabbed: a keyboard node that also reports a pointer. Taken on its first letter key. */
    private final HashSet<Integer> probing = new HashSet<>();
    /** Nodes that moved or clicked: the pointer path's mouse, never taken while the node exists. */
    private final HashSet<String> pointers = new HashSet<>();
    /** Last logged outcome per node: a node rejected on every scan is logged once. */
    private final HashMap<String, String> verdicts = new HashMap<>();

    MacKeyboard(IMacKeyboard target) {
        super("xdesk-mac-keyboard");
        this.target = target;
    }

    void finish() {
        active = false;
        interrupt();
        try { join(); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
    }

    private void log(String node, String verdict) {
        if (!verdict.equals(verdicts.put(node, verdict))) Log.i("XdesxInjector", "keyboard " + node + " " + verdict);
    }

    private String node(int fd) {
        for (java.util.Map.Entry<String, Integer> e : devices.entrySet()) if (e.getValue() == fd) return e.getKey();
        return "?";
    }

    private void scan() {
        String[] nodes = new File("/dev/input").list();
        if (nodes == null) return;
        java.util.List<String> present = java.util.Arrays.asList(nodes);
        pointers.retainAll(present);
        verdicts.keySet().retainAll(present);
        for (String node : nodes) {
            if (!node.startsWith("event") || devices.containsKey(node) || pointers.contains(node) || devices.size() >= 32) continue;
            int fd = Evdev.open("/dev/input/" + node);
            if (fd < 0) {
                log(node, "rejected: cannot open (" + fd + ")");
                continue;
            }
            String name = Evdev.name(fd);
            int caps = Evdev.capabilities(fd);
            // Never take a mouse or a touchscreen away from its existing pointer path.
            String why = (caps & Evdev.CAP_KEYBOARD) == 0 ? "no letter keys, capabilities " + caps
                    : UhidKeyboard.owned(name) ? "xdesx's own keyboard" : null;
            if (why != null) {
                Evdev.close(fd);
                log(node, "rejected (" + why + "): " + name);
                continue;
            }
            devices.put(node, fd);
            names.put(fd, name);
            if (caps != Evdev.CAP_KEYBOARD) {
                // Letter keys and a pointer in one node: Logitech merges a device's HID collections, so a keyboard can
                // claim a mouse and a mouse a keyboard. What it sends decides (run).
                probing.add(fd);
                log(node, "opened, taken on its first letter key unless it moves first: " + name);
            } else if (Evdev.grabIdleKeyboard(fd)) {
                log(node, "grabbed: " + name);
            } else {
                devices.remove(node);
                names.remove(fd);
                Evdev.close(fd);
                log(node, "rejected (grab refused or a key held): " + name);
            }
        }
    }

    private static boolean letter(int code) {
        return code >= 16 && code <= 25 || code >= 30 && code <= 38 || code >= 44 && code <= 50; // KEY_Q..P, A..L, Z..M
    }

    /** Closes a node, releasing in X the keys it still holds. Closing ends a grab. */
    private void forget(int fd) throws RemoteException {
        devices.values().remove(fd);
        Evdev.close(fd);
        for (int scan : held.heldBy(fd)) sendKey(fd, scan, 0);
        names.remove(fd);
        dropped.remove(fd);
        probing.remove(fd);
    }

    @Override public void run() {
        int[] events = new int[256 * Evdev.STRIDE];
        long nextScan = 0;
        int watch = -1;
        try {
            watch = Evdev.watchDevices();
            while (active) {
                long now = SystemClock.uptimeMillis();
                if (now >= nextScan) {
                    scan();
                    nextScan = now + (devices.isEmpty() ? 250 : 2000);
                }
                Integer[] open = devices.values().toArray(new Integer[0]);
                int[] fds = new int[open.length];
                for (int i = 0; i < open.length; i++) fds[i] = open[i];
                int count = Evdev.poll(fds, fds.length, events, 100, watch);
                if (count < 0) {
                    Log.w("XdesxInjector", "keyboard reader ended: poll " + count);
                    break;
                }
                for (int i = 0; active && i < count; i++) {
                    int offset = i * Evdev.STRIDE;
                    if (events[offset + 1] == Evdev.DEVICES_CHANGED) { nextScan = 0; continue; }
                    int fd = fds[events[offset]];
                    if (!names.containsKey(fd)) continue;
                    int type = events[offset + 1], code = events[offset + 2];
                    if (type == Evdev.GONE) {
                        forget(fd);
                        nextScan = 0;
                        continue;
                    }
                    if (type == Evdev.EV_REL && (code == Evdev.REL_X || code == Evdev.REL_Y)
                            || type == Evdev.EV_KEY && code == Evdev.BTN_LEFT) {
                        // Only nodes that also report a pointer get here: give it back to the pointer path for good
                        String node = node(fd);
                        pointers.add(node);
                        log(node, "rejected (moved or clicked, a pointer): " + names.get(fd));
                        forget(fd);
                        continue;
                    }
                    if (probing.contains(fd)) {
                        // Android still has its keys. A letter key coming up shows a keyboard; take it once idle.
                        if (type == Evdev.EV_KEY && events[offset + 3] == 0 && letter(code) && Evdev.grabIdleKeyboard(fd)) {
                            probing.remove(fd);
                            log(node(fd), "grabbed: " + names.get(fd));
                        }
                        continue;
                    }
                    if (type == Evdev.EV_SYN && code == 3) dropped.add(fd); // SYN_DROPPED
                    if (dropped.contains(fd)) {
                        if (type == Evdev.EV_SYN && code == 0) { // first complete SYN_REPORT
                            int[] down = Evdev.pressedKeys(fd);
                            // An unreadable node cannot safely keep keys held. Its next report or removal recovers it.
                            for (int scan : held.heldBy(fd)) {
                                if (down == null || java.util.Arrays.binarySearch(down, scan) < 0) sendKey(fd, scan, 0);
                            }
                            if (down != null) for (int scan : down) sendKey(fd, scan, 1);
                            dropped.remove(fd);
                        }
                        continue;
                    }
                    if (type == Evdev.EV_KEY) sendKey(fd, code, events[offset + 3]);
                }
            }
        } catch (RemoteException | LinkageError e) {
            Log.w("XdesxInjector", "Mac keyboard capture ended", e);
        } finally {
            Evdev.close(watch);
            for (int fd : devices.values()) Evdev.close(fd);
            try { target.reset(); } catch (RemoteException ignored) { }
        }
    }

    private void sendKey(int fd, int scan, int value) throws RemoteException {
        String device = held.update(fd, names.get(fd), scan, value);
        if (device != null) target.key(device, scan, value);
    }
}
