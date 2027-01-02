"""Run under xvfb-run -a python3 test-window-close.py /path/to/xdesx-window (Linux)."""
import ctypes as C
import os
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import tempfile


class ClientMessage(C.Structure):
    _fields_ = [("type", C.c_int), ("serial", C.c_ulong), ("sent", C.c_int),
                ("display", C.c_void_p), ("window", C.c_ulong), ("message", C.c_ulong),
                ("format", C.c_int), ("values", C.c_long * 5), ("pad", C.c_long * 24)]


x = C.CDLL("libX11.so.6")
x.XOpenDisplay.restype = C.c_void_p
display = C.c_void_p(x.XOpenDisplay(None))
assert display.value, "X display required"
protocols = x.XInternAtom(display, b"WM_PROTOCOLS", 0)
delete = x.XInternAtom(display, b"WM_DELETE_WINDOW", 0)


def exercise(root, menu, listener, how):
    title = root / "titles" / "1"
    title.parent.mkdir(exist_ok=True)
    title.with_suffix(".class").write_text("test.window")
    p = subprocess.Popen([sys.argv[1], "1", title], env=dict(os.environ, XDESK_MENU=menu, TMPDIR=str(root)))
    try:
        conn, _ = listener.accept()
        with conn:
            key = conn.recv(128).split()[0].decode()
        with socket.socket(socket.AF_UNIX) as control, socket.socket(socket.AF_UNIX) as frames:
            path = str(root / ("xdesx-" + key))
            control.connect(path)
            control.settimeout(3)
            control.sendall(struct.pack("!ii", 0, -14))
            reader = control.makefile("rb")
            op, cookie, _ = struct.unpack("!III", reader.read(12))
            assert op == 14
            window = cookie ^ int(key[:8], 16)
            frames.connect(path)
            frames.sendall(struct.pack("!ii", -1, 1))
            if how == "broken":
                frames.shutdown(socket.SHUT_WR)
                assert p.wait(timeout=2) != 0
                assert all(op != 0 for op, _, _ in struct.iter_unpack("!III", reader.read()))
                return
            # connect() only queues the stream. The proxy accepts peers in order,
            # so completing a cursor reset proves it read the frame handshake.
            with socket.socket(socket.AF_UNIX) as cursor:
                cursor.settimeout(3)
                cursor.connect(path)
                cursor.sendall(struct.pack("!II32x", 0, 32))
                assert cursor.recv(1) == b""
            event = ClientMessage(type=33, display=display, window=window, message=protocols,
                                  format=32, values=(C.c_long * 5)(delete))
            x.XSendEvent(display, window, 0, 0, C.byref(event))
            x.XFlush(display)
            while struct.unpack("!III", reader.read(12))[0] != 0:
                pass  # resize/focus messages may already be queued
            # Deliberately leave control open while the frame thread gets a turn.
            assert not select.select([frames], [], [], 0.05)[0], "frame EOF raced normal CLOSE"
            if how == "stalled":
                assert p.wait(timeout=3) != 0
                return
            reader.close()
            control.close()
            assert p.wait(timeout=0.5) == 0
            assert frames.recv(1) == b""
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()


with tempfile.TemporaryDirectory() as work, socket.socket(socket.AF_UNIX) as listener:
    name = "close-test-" + str(os.getpid())
    listener.bind("\0" + name)
    listener.settimeout(3)
    listener.listen()
    for case in ["normal"] * 10 + ["broken", "stalled"]:
        exercise(Path(work), name, listener, case)
print("PASS WM_DELETE_WINDOW, independent frame reader, broken stream and stalled control peer")
