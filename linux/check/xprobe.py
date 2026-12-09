#!/usr/bin/env python3
"""The few X questions xdesk's input check has to ask, without installing a single tool.

A fresh XDesk image ships no xinput, no xdotool and no xclip (xprop, xwininfo, xmodmap and xdpyinfo it does have),
so the three things those tools would answer are asked here instead, through ctypes on the libX11/libXi/libXtst the
image already has. No headers, no compiler, nothing written anywhere.

  xprobe.py devices            one line per X input device: id|name|keyboard|pointer
  xprobe.py warp DX DY         move the pointer by DX,DY the way xdotool mousemove_relative does (XTest) and print
                               the change the server reports
  xprobe.py clip-write FILE    own the CLIPBOARD selection with FILE's bytes and serve requests, then exit
  xprobe.py clip-read          read the CLIPBOARD selection, print "sha256 size" on one line
  xprobe.py clip-selftest FILE write and read it back in one process (does the probe itself work here)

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
X.XListInputDevices = None
LIB_XI = ctypes.util.find_library("Xi")
if LIB_XI:
    XI = ctypes.CDLL(LIB_XI)
    XI.XListInputDevices.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
    XI.XListInputDevices.restype = ctypes.c_void_p

PROPERTY_CHANGE_MASK = 1 << 22
SELECTION_REQUEST = 30
SELECTION_NOTIFY = 31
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
    deadline = time.time() + timeout
    while time.time() < deadline:
        while X.XPending(display):
            X.XNextEvent(display, addr)
            if ctypes.cast(buf, ctypes.POINTER(ctypes.c_int)).contents.value == kind:
                return True
        time.sleep(0.005)
    return False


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


def cmd_clip_write(path, timeout=20.0):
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
    served = 0
    deadline = time.time() + timeout
    while time.time() < deadline:
        if not wait_event(display, buf, addr, SELECTION_REQUEST, max(0.0, deadline - time.time())):
            break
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
        served += 1
        print("served %d %d" % (request.target, len(text)))
        sys.stdout.flush()
        if served >= 4:      # the phone's clipboard and a reader or two: enough, then let go
            break
    X.XCloseDisplay(display)
    return 0


def read_selection(display, window, selection, target, timeout=10.0):
    prop = X.XInternAtom(display, b"XDESK_CHECK_CLIPBOARD", 0)
    X.XConvertSelection(display, selection, target, prop, window, 0)
    X.XSync(display, 0)
    buf, addr = event_buffer()
    if not wait_event(display, buf, addr, SELECTION_NOTIFY, timeout):
        return None
    notify = ctypes.cast(buf, ctypes.POINTER(XSelectionEvent)).contents
    if not notify.property:
        return None
    actual_type = ctypes.c_ulong()
    actual_format = ctypes.c_int()
    count = ctypes.c_ulong()
    after = ctypes.c_ulong()
    data = ctypes.POINTER(ctypes.c_ubyte)()
    status = X.XGetWindowProperty(display, window, prop, 0, 1 << 24, 0, ANY_PROPERTY_TYPE,
                                  ctypes.byref(actual_type), ctypes.byref(actual_format), ctypes.byref(count),
                                  ctypes.byref(after), ctypes.byref(data))
    if status != 0 or not data:
        return None
    payload = ctypes.string_at(data, count.value) if actual_format.value == 8 else b""
    X.XFree(data)
    return payload


def cmd_clip_read():
    display = open_display()
    root = X.XDefaultRootWindow(display)
    window = X.XCreateSimpleWindow(display, root, -10, -10, 1, 1, 0, 0, 0)
    selection = X.XInternAtom(display, b"CLIPBOARD", 0)
    for name in (b"UTF8_STRING", b"STRING", b"TEXT"):
        payload = read_selection(display, window, selection, X.XInternAtom(display, name, 0))
        if payload:
            print("%s %d" % (hashlib.sha256(payload).hexdigest(), len(payload)))
            X.XCloseDisplay(display)
            return 0
    sys.stderr.write("nothing on the CLIPBOARD selection\n")
    X.XCloseDisplay(display)
    return 1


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
        if command == "clip-write" and len(argv) == 3:
            return cmd_clip_write(argv[2])
        if command == "clip-read":
            return cmd_clip_read()
        if command == "clip-selftest" and len(argv) == 3:
            return cmd_clip_selftest(argv[2])
    except Exception as error:                      # noqa: BLE001 - a probe reports, it does not crash
        sys.stderr.write("%s: %s\n" % (type(error).__name__, error))
        return 1
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
