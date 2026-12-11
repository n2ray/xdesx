#!/usr/bin/env python3
"""Stands in for xdesx's LinuxCamera when testing xdesx-camera without the app: announces two cameras, answers
"start" with a memfd and frames in Android's YUV_420_888 layout as Qualcomm gives it (NV21: V and U interleaved,
pixel stride 2, padded rows), a test pattern whose top-left quarter is white and top-right red, so a rotation
shows. Usage: fake-phone.py SOCKET ROTATION [WIDTH HEIGHT]"""
import os, socket, sys, time

path, rot = sys.argv[1], int(sys.argv[2])
W, H = (int(sys.argv[3]), int(sys.argv[4])) if len(sys.argv) > 4 else (1280, 720)
SIZES = f"{W}x{H},640x480,320x240"
YS = W + 64  # padded rows, as some HALs do
y = bytearray(b"\x40" * (YS * H))
uv = bytearray(b"\x80" * (YS * (H // 2)))
for r in range(H // 2):
    for c in range(W // 2):
        y[r * YS + c] = 235  # white
    for c in range(W // 2, W):
        y[r * YS + c] = 81  # red: Y 81, U 90, V 240
for r in range(H // 4):
    for c in range(W // 4, W // 2):
        uv[r * YS + 2 * c] = 240      # V first (NV21)
        uv[r * YS + 2 * c + 1] = 90   # U
frame = bytes(y) + bytes(uv)
slot = len(frame)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(path)
s.sendall(f"cameras 2\ncam 0 {SIZES} Phone back camera\ncam 1 {SIZES} Phone front camera\n".encode())
f = s.makefile("r")
streaming = set()
fd = None
s.setblocking(False)
n = 0
buf = b""
while True:
    try:
        data = s.recv(4096)
        if not data:
            break
        buf += data
    except BlockingIOError:
        pass
    while b"\n" in buf:
        l, buf = buf.split(b"\n", 1)
        w = l.decode().split()
        print("<", l.decode(), flush=True)
        if w[0] == "start":
            cam = int(w[1])
            if fd is None:
                fd = os.memfd_create("cam")
                os.ftruncate(fd, 3 * slot)
            socket.send_fds(s, [f"buf {cam} {3 * slot}\n".encode()], [fd])
            streaming.add(cam)
        elif w[0] == "stop":
            streaming.discard(int(w[1]))
    for cam in streaming:
        off = (n % 3) * slot
        os.pwrite(fd, frame, off)
        # U plane starts one byte after V's start (NV21), V at the plane start
        s.send(f"f {cam} {off} {W} {H} {rot} {YS} {YS * H + 1} {YS * H} {YS} 2\n".encode())
        n += 1
    time.sleep(1 / 30)
