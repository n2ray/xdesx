#!/usr/bin/env python3
"""The few X questions xdesk's input check has to ask, without installing a single tool.

A fresh XDesk image ships no xinput, no xdotool and no xclip (xprop, xwininfo, xmodmap and xdpyinfo it does have),
so the three things those tools would answer are asked here instead, through ctypes on the libX11/libXi/libXtst the
image already has. No headers, no compiler, nothing written anywhere.

  xprobe.py devices            one line per X input device: id|name|keyboard|pointer
  xprobe.py warp DX DY         move the pointer by DX,DY the way xdotool mousemove_relative does (XTest) and print
                               the change the server reports
  xprobe.py key KEYSYM         press and release a key with no modifier (XTest), into the focused window
  xprobe.py activate WINDOW    make a window active (an EWMH request to the WM, as a panel does)
  xprobe.py fullscreen WINDOW add|remove
                               ask the WM for fullscreen, as a panel's window menu does (not the program's own F11)
  xprobe.py clip-write FILE    own the CLIPBOARD selection with FILE's bytes and serve requests until killed
  xprobe.py clip-read          read the CLIPBOARD selection, print "sha256 size" on one line
  xprobe.py clip-selftest FILE write and read it back in one process (does the probe itself work here)
  xprobe.py xsettings         who owns this display's settings (_XSETTINGS_S0): its pid, Gdk/WindowScalingFactor and
                              Xft/DPI, which is what GTK programs are told to draw at (display-check.sh l)

Every command exits 0 on success, 2 when the X server or a library is missing, 1 otherwise. Text is UTF-8.
"""
import ctypes
import ctypes.util
import hashlib
import sys
import time

LIB_X11 = ctypes.util.find_library("X11")
if not LIB_X11:
    sys.stderr.write("no libX11\n")
    sys.exit(2)
X = ctypes.CDLL(LIB_X11)

X.XOpenDisplay.argtypes = [ctypes.c_char_p]
X.XOpenDisplay.restype = ctypes.c_void_p
X.XCloseDisplay.argtypes = [ctypes.c_void_p]
X.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
X.XDefaultRootWindow.restype = ctypes.c_ulong
X.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
X.XInternAtom.restype = ctypes.c_ulong
X.XCreateSimpleWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint,
                                  ctypes.c_uint, ctypes.c_uint, ctypes.c_ulong, ctypes.c_ulong]
X.XCreateSimpleWindow.restype = ctypes.c_ulong
X.XSetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
X.XGetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
X.XGetSelectionOwner.restype = ctypes.c_ulong
X.XConvertSelection.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong,
                                ctypes.c_ulong]
X.XChangeProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int,
                              ctypes.c_int, ctypes.c_char_p, ctypes.c_int]
# The same library again for the one call whose data is an array of atoms: ctypes keeps argtypes per function
# object, and one of the two would win over the other.
X32 = ctypes.CDLL(LIB_X11)
X32.XChangeProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int,
                                ctypes.c_int, ctypes.c_void_p, ctypes.c_int]
X.XGetWindowProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_long, ctypes.c_long,
                                 ctypes.c_int, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                                 ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_ulong),
                                 ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ubyte))]
X.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
X.XSendEvent.restype = ctypes.c_int
X.XPending.argtypes = [ctypes.c_void_p]
X.XPending.restype = ctypes.c_int
X.XNextEvent.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
X.XFlush.argtypes = [ctypes.c_void_p]
X.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
X.XFree.argtypes = [ctypes.c_void_p]
X.XQueryPointer.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                            ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
                            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
                            ctypes.POINTER(ctypes.c_uint)]
X.XGetAtomName.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
X.XGetAtomName.restype = ctypes.c_char_p
X.XSetInputFocus.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong]
X.XStringToKeysym.argtypes = [ctypes.c_char_p]
X.XStringToKeysym.restype = ctypes.c_ulong
X.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
X.XKeysymToKeycode.restype = ctypes.c_ubyte
X.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
X.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
X.XListInputDevices = None
LIB_XI = ctypes.util.find_library("Xi")
if LIB_XI:
    XI = ctypes.CDLL(LIB_XI)
    XI.XListInputDevices.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    XI.XListInputDevices.restype = ctypes.c_void_p

PROPERTY_CHANGE_MASK = 1 << 22
SELECTION_REQUEST = 30
SELECTION_NOTIFY = 31
SELECTION_CLEAR = 29
PROP_MODE_REPLACE = 0
ANY_PROPERTY_TYPE = 0
EVENT_SIZE = 24 * 8   # XEvent, largest member on a 64-bit host


class XSelectionRequestEvent(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p), ("owner", ctypes.c_ulong), ("requestor", ctypes.c_ulong),
                ("selection", ctypes.c_ulong), ("target", ctypes.c_ulong), ("property", ctypes.c_ulong),
                ("time", ctypes.c_ulong)]


class XSelectionEvent(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p), ("requestor", ctypes.c_ulong), ("selection", ctypes.c_ulong),
                ("target", ctypes.c_ulong), ("property", ctypes.c_ulong), ("time", ctypes.c_ulong)]


class XInputClassInfo(ctypes.Structure):
    _fields_ = [("input_class", ctypes.c_ubyte), ("event_type_base", ctypes.c_ubyte)]


class XDeviceInfo(ctypes.Structure):
    _fields_ = [("id", ctypes.c_ulong), ("type", ctypes.c_ulong), ("name", ctypes.c_char_p),
                ("num_classes", ctypes.c_int), ("inputclassinfo", ctypes.POINTER(XInputClassInfo))]


def open_display():
    display = X.XOpenDisplay(None)
    if not display:
        sys.stderr.write("no X display (is DISPLAY set? run this in the desktop's terminal)\n")
        sys.exit(2)
    return display


def event_buffer():
    buf = ctypes.create_string_buffer(EVENT_SIZE)
    return buf, ctypes.cast(buf, ctypes.c_void_p)


def wait_event(display, buf, addr, kind, timeout):
    """The next event of this type, or None after timeout seconds."""
    return wait_event_any(display, buf, addr, (kind,), timeout)


def wait_event_any(display, buf, addr, kinds, timeout):
    """The type of the next event that is one of these, or None after timeout seconds."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        while X.XPending(display):
            X.XNextEvent(display, addr)
            kind = ctypes.cast(buf, ctypes.POINTER(ctypes.c_int)).contents.value
            if kind in kinds:
                return kind
        time.sleep(0.005)
    return None


def cmd_devices():
    if not LIB_XI:
        sys.stderr.write("no libXi: the X server's device list is not reachable\n")
        return 2
    display = open_display()
    count = ctypes.c_int()
    listing = XI.XListInputDevices(display, ctypes.byref(count))
    if not listing:
        sys.stderr.write("XListInputDevices failed\n")
        return 1
    infos = (XDeviceInfo * count.value).from_address(listing)
    for info in infos:
        # XI1's class array is not laid out the same way by every server; a class list only counts when every
        # entry is one of the seven XInput classes.
        classes = []
        readable = bool(info.inputclassinfo) and 0 < info.num_classes <= 8
        for j in range(info.num_classes if readable else 0):
            value = info.inputclassinfo[j].input_class
            if not 1 <= value <= 7:
                readable = False
                break
            classes.append(value)
        keyboard = 1 in classes         # KeyClass
        pointer = 2 in classes or 3 in classes   # ButtonClass or ValuatorClass
        print("%d|%s|%s|%d" % (info.id, info.name.decode("utf-8", "replace"),
                               ",".join(str(c) for c in classes) if readable else "?",
                               (int(keyboard) | int(pointer) << 1) if readable else -1))
    X.XFree(listing)
    X.XCloseDisplay(display)
    return 0


def pointer_position(display, root):
    r = ctypes.c_ulong()
    c = ctypes.c_ulong()
    rx = ctypes.c_int()
    ry = ctypes.c_int()
    wx = ctypes.c_int()
    wy = ctypes.c_int()
    mask = ctypes.c_uint()
    X.XQueryPointer(display, root, ctypes.byref(r), ctypes.byref(c), ctypes.byref(rx), ctypes.byref(ry),
                    ctypes.byref(wx), ctypes.byref(wy), ctypes.byref(mask))
    return rx.value, ry.value


def cmd_warp(dx, dy):
    library = ctypes.util.find_library("Xtst")
    if not library:
        sys.stderr.write("no libXtst (the X server's own relative motion is not reachable)\n")
        return 2
    xtst = ctypes.CDLL(library)
    xtst.XTestFakeRelativeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
    xtst.XTestFakeRelativeMotionEvent.restype = ctypes.c_int
    display = open_display()
    root = X.XDefaultRootWindow(display)
    before = pointer_position(display, root)
    xtst.XTestFakeRelativeMotionEvent(display, dx, dy, 0)
    X.XSync(display, 0)
    after = pointer_position(display, root)
    print("%d %d" % (after[0] - before[0], after[1] - before[1]))
    X.XCloseDisplay(display)
    return 0


def cmd_clip_write(path, timeout=120.0):
    display = open_display()
    root = X.XDefaultRootWindow(display)
    window = X.XCreateSimpleWindow(display, root, 0, 0, 1, 1, 0, 0, 0)
    selection = X.XInternAtom(display, b"CLIPBOARD", 0)
    utf8 = X.XInternAtom(display, b"UTF8_STRING", 0)
    targets = X.XInternAtom(display, b"TARGETS", 0)
    text = open(path, "rb").read()
    X.XSetSelectionOwner(display, selection, window, 0)
    X.XSync(display, 0)
    if X.XGetSelectionOwner(display, selection) != window:
        sys.stderr.write("could not take the CLIPBOARD selection\n")
        return 1
    print("owner %d %d" % (window, len(text)))
    sys.stdout.flush()
    buf, addr = event_buffer()
    started = time.time()
    # Serve for as long as the check needs the selection, never for a fixed count: the reader that comes after a
    # takeover must find an owner, and a writer that quits early makes "nothing on the CLIPBOARD selection" look like
    # the X server's answer when it is only the probe's own doing.
    deadline = started + timeout
    while time.time() < deadline:
        kind = wait_event_any(display, buf, addr, (SELECTION_REQUEST, SELECTION_CLEAR), max(0.0, deadline - time.time()))
        if kind is None:
            break
        if kind == SELECTION_CLEAR:
            # XDesk took the selection over: from here on it serves it, and this process has nothing left to do.
            print("cleared %d" % (int((time.time() - started) * 1000)))
            sys.stdout.flush()
            continue
        request = ctypes.cast(buf, ctypes.POINTER(XSelectionRequestEvent)).contents
        prop = request.property or request.target
        if request.target == targets:
            # TARGETS: the atoms this selection can be had as, 32-bit each (XA_ATOM is 4)
            atoms = [utf8, X.XInternAtom(display, b"STRING", 0), X.XInternAtom(display, b"TEXT", 0)]
            payload = (ctypes.c_ulong * len(atoms))(*atoms)
            X32.XChangeProperty(display, request.requestor, prop, 4, 32, PROP_MODE_REPLACE,
                                ctypes.cast(payload, ctypes.c_void_p), len(atoms))
        elif request.target in (utf8, X.XInternAtom(display, b"STRING", 0), X.XInternAtom(display, b"TEXT", 0)):
            X.XChangeProperty(display, request.requestor, prop, request.target, 8, PROP_MODE_REPLACE,
                              text, len(text))
        else:
            prop = 0
        notify = XSelectionEvent()
        notify.type = SELECTION_NOTIFY
        notify.send_event = 1
        notify.display = display
        notify.requestor = request.requestor
        notify.selection = request.selection
        notify.target = request.target
        notify.property = prop
        notify.time = request.time
        X.XSendEvent(display, request.requestor, 0, 0, ctypes.byref(notify))
        X.XFlush(display)
        print("served %s %d %d" % (X.XGetAtomName(display, request.target) or b"?", request.requestor, len(text)))
        sys.stdout.flush()
    X.XCloseDisplay(display)
    return 0


def read_selection(display, window, selection, target, timeout=10.0):
    """(payload, why): payload is the bytes the owner answered with, None if it did not answer at all."""
    prop = X.XInternAtom(display, b"XDESK_CHECK_CLIPBOARD", 0)
    X.XConvertSelection(display, selection, target, prop, window, 0)
    X.XSync(display, 0)
    buf, addr = event_buffer()
    if not wait_event(display, buf, addr, SELECTION_NOTIFY, timeout):
        return None, "no SelectionNotify within %d s" % timeout
    notify = ctypes.cast(buf, ctypes.POINTER(XSelectionEvent)).contents
    if not notify.property:
        return None, "the owner refused the target"
    actual_type = ctypes.c_ulong()
    actual_format = ctypes.c_int()
    count = ctypes.c_ulong()
    after = ctypes.c_ulong()
    data = ctypes.POINTER(ctypes.c_ubyte)()
    status = X.XGetWindowProperty(display, window, prop, 0, 1 << 24, 0, ANY_PROPERTY_TYPE,
                                  ctypes.byref(actual_type), ctypes.byref(actual_format), ctypes.byref(count),
                                  ctypes.byref(after), ctypes.byref(data))
    if status != 0 or not data:
        return None, "the property the answer was to be in could not be read"
    payload = ctypes.string_at(data, count.value) if actual_format.value == 8 else b""
    X.XFree(data)
    return payload, "answered with %d bytes" % len(payload)


def cmd_clip_read():
    display = open_display()
    root = X.XDefaultRootWindow(display)
    window = X.XCreateSimpleWindow(display, root, -10, -10, 1, 1, 0, 0, 0)
    selection = X.XInternAtom(display, b"CLIPBOARD", 0)
    owner = X.XGetSelectionOwner(display, selection)
    if not owner:
        sys.stderr.write("no one owns the CLIPBOARD selection (the writer let go of it)\n")
        X.XCloseDisplay(display)
        return 1
    if owner == root:
        who = "XDesk owns it (the server took the selection over)"
    else:
        who = "owner 0x%x (a client)" % owner
    notes = []
    for name in (b"UTF8_STRING", b"STRING", b"TEXT"):
        payload, why = read_selection(display, window, selection, X.XInternAtom(display, name, 0))
        if payload:
            print("%s %d" % (hashlib.sha256(payload).hexdigest(), len(payload)))
            X.XCloseDisplay(display)
            return 0
        notes.append("%s: %s" % (name.decode(), why))
    sys.stderr.write("%s; %s\n" % (who, "; ".join(notes)))
    X.XCloseDisplay(display)
    return 1


class XClientMessageEvent(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p), ("window", ctypes.c_ulong), ("message_type", ctypes.c_ulong),
                ("format", ctypes.c_int), ("data", ctypes.c_long * 5)]


SUBSTRUCTURE_NOTIFY = 1 << 19
SUBSTRUCTURE_REDIRECT = 1 << 20


def send_to_window_manager(display, window, message, values):
    """One EWMH client message, the way wmctrl and the panel send them: a program asking the WM for a state."""
    root = X.XDefaultRootWindow(display)
    event = XClientMessageEvent()
    event.type = 33                     # ClientMessage
    event.send_event = 1
    event.display = display
    event.window = window
    event.message_type = X.XInternAtom(display, message, 0)
    event.format = 32
    for i, value in enumerate(values[:5]):
        event.data[i] = value
    X.XSendEvent(display, root, 0, SUBSTRUCTURE_NOTIFY | SUBSTRUCTURE_REDIRECT, ctypes.byref(event))
    X.XSync(display, 0)


def cmd_activate(window):
    """Make a window the active one, so a key the WM or the program handles goes to it."""
    display = open_display()
    target = int(window, 0)
    # Both: the EWMH request the WM's focus policy hears, and the focus itself, which a WM that honours a
    # click-to-focus policy may move again later but not before the key that follows.
    send_to_window_manager(display, target, b"_NET_ACTIVE_WINDOW", [2, 0, 0, 2, 0])
    X.XSetInputFocus(display, target, 2, 0)
    X.XSync(display, 0)
    X.XCloseDisplay(display)
    return 0


def cmd_fullscreen(window, action):
    """Ask the WM for fullscreen (add) or its end (remove), as a panel's window menu does: not the program's own F11."""
    display = open_display()
    enable = 1 if action == "add" else 0
    send_to_window_manager(display, int(window, 0), b"_NET_WM_STATE",
                           [enable, X.XInternAtom(display, b"_NET_WM_STATE_FULLSCREEN", 0), 0, 2, 0])
    X.XCloseDisplay(display)
    return 0


def cmd_key(keysym_name):
    """Press and release a key into the focused window, with no modifier (XTest, as xdotool does)."""
    library = ctypes.util.find_library("Xtst")
    if not library:
        sys.stderr.write("no libXtst (a key cannot be sent)\n")
        return 2
    xtst = ctypes.CDLL(library)
    xtst.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
    xtst.XTestFakeKeyEvent.restype = ctypes.c_int
    display = open_display()
    keysym = X.XStringToKeysym(keysym_name.encode())
    if not keysym:
        sys.stderr.write("no such keysym: %s\n" % keysym_name)
        X.XCloseDisplay(display)
        return 2
    keycode = X.XKeysymToKeycode(display, keysym)
    if not keycode:
        sys.stderr.write("keysym %s has no keycode in this keymap\n" % keysym_name)
        X.XCloseDisplay(display)
        return 2
    xtst.XTestFakeKeyEvent(display, keycode, 1, 0)
    xtst.XTestFakeKeyEvent(display, keycode, 0, 0)
    X.XSync(display, 0)
    X.XCloseDisplay(display)
    return 0


def cmd_clip_selftest(path):
    import subprocess
    writer = subprocess.Popen([sys.executable, __file__, "clip-write", path], stdout=subprocess.PIPE)
    line = writer.stdout.readline().decode() if writer.stdout else ""
    if not line.startswith("owner"):
        writer.kill()
        sys.stderr.write("clip-write did not take the selection\n")
        return 1
    code = cmd_clip_read()
    writer.kill()
    return code


def xsettings_int(raw, name):
    """The value of one INTEGER setting of an XSETTINGS packet, or None.

    A setting is [type:1][pad:1][namelen:2][name][pad to four][serial:4][value:4], one after the other from offset 12
    (serial, count). So the four bytes before the name are its type and its length, and the value follows the name
    rounded up to four and the serial. Both sides are this machine, so the packet is in its byte order.
    """
    at = raw.find(name)
    while at >= 4:
        namelen = int.from_bytes(raw[at - 2:at], sys.byteorder)
        value_at = at + ((namelen + 3) & ~3) + 4
        if raw[at - 4] == 0 and value_at + 4 <= len(raw):
            return int.from_bytes(raw[value_at:value_at + 4], sys.byteorder, signed=True)
        at = raw.find(name, at + 1)
    return None


def cmd_xsettings():
    """Who owns this display's settings (_XSETTINGS_S0) and what it says GTK programs must draw at."""
    display = open_display()
    owner = X.XGetSelectionOwner(display, X.XInternAtom(display, b"_XSETTINGS_S0", 0))
    print("owner=0x%x" % owner)
    if not owner:
        X.XCloseDisplay(display)
        return 0
    for prop, name in ((b"_NET_WM_PID", "pid"), (b"_XSETTINGS_SETTINGS", "settings")):
        actual_type = ctypes.c_ulong()
        actual_format = ctypes.c_int()
        count = ctypes.c_ulong()
        after = ctypes.c_ulong()
        data = ctypes.POINTER(ctypes.c_ubyte)()
        status = X.XGetWindowProperty(display, owner, X.XInternAtom(display, prop, 0), 0, 1 << 24, 0,
                                      ANY_PROPERTY_TYPE, ctypes.byref(actual_type), ctypes.byref(actual_format),
                                      ctypes.byref(count), ctypes.byref(after), ctypes.byref(data))
        value = b""
        if status == 0 and data and actual_format.value == 8:
            value = ctypes.string_at(data, count.value)
        pid = 0
        if status == 0 and data and actual_format.value == 32:
            pid = ctypes.cast(data, ctypes.POINTER(ctypes.c_long))[0]
        if data:
            X.XFree(data)
        if name == "pid":
            print("pid=%d" % pid)
        else:
            for setting in (b"Gdk/WindowScalingFactor", b"Xft/DPI"):
                got = xsettings_int(value, setting)
                print("%s=%s" % (setting.decode(), "none" if got is None else got))
    X.XCloseDisplay(display)
    return 0


def main(argv):
    if len(argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    command = argv[1]
    try:
        if command == "devices":
            return cmd_devices()
        if command == "warp" and len(argv) == 4:
            return cmd_warp(int(argv[2]), int(argv[3]))
        if command == "key" and len(argv) == 3:
            return cmd_key(argv[2])
        if command == "activate" and len(argv) == 3:
            return cmd_activate(argv[2])
        if command == "fullscreen" and len(argv) == 4 and argv[3] in ("add", "remove"):
            return cmd_fullscreen(argv[2], argv[3])
        if command == "clip-write" and len(argv) == 3:
            return cmd_clip_write(argv[2])
        if command == "clip-read":
            return cmd_clip_read()
        if command == "clip-selftest" and len(argv) == 3:
            return cmd_clip_selftest(argv[2])
        if command == "xsettings":
            return cmd_xsettings()
    except Exception as error:                      # noqa: BLE001 - a probe reports, it does not crash
        sys.stderr.write("%s: %s\n" % (type(error).__name__, error))
        return 1
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
