#!/usr/bin/env python3
"""A termux-va daemon that answers every access unit with a frame, at once.

The two other fixtures are one-sided: va-stub-daemon.py never answers (the
client must fail), unit-dump.py keeps the units and produces nothing (the
bitstream is what is being looked at).  This one is for the *timing*: a decoder
that is never the bottleneck, so what a client measures is the bridge.

    python3 va-stub-frames.py SOCKET
    TERMUX_VA_SOCKET=SOCKET DEC_SYNC=1 va-decode-probe clip.mp4 300

DEC_SYNC makes the probe wait for each picture before it sends the next packet -
what Firefox (vaSyncSurface/export) and mpv's hwdec=vaapi (map) do - so the
probe's frames per second is the rate a real client gets.  Against this daemon
that rate is the bridge's own ceiling: a bridge that holds a picture until the
next descriptor answers one picture per client iteration, i.e. per drain
interval, and the run reports a fraction of the stream's rate.

The frame it invents is a flat NV12 of the size the handshake announced, which
is what the bridge copies into the client's surface; the pixels are never
looked at.
"""
import os
import socket
import struct
import sys
import time

HELLO_MAGIC = 0x444D4400
XFER_INLINE = 0
FMTDESC_SENTINEL = 0xFFFFFFFF
CAP_FRAME_PTS = 0x00000001


def recv_exact(conn, n):
    buf = b""
    while len(buf) < n:
        d = conn.recv(n - len(buf))
        if not d:
            return None
        buf += d
    return buf


def words(*vals):
    return b"".join(struct.pack(">I", v) for v in vals)


def main():
    path = sys.argv[1]
    if os.path.exists(path):
        os.unlink(path)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(path)
    srv.listen(8)
    print(f"frames: listening on {path}", flush=True)
    conn, _ = srv.accept()
    hello = recv_exact(conn, 24)
    if hello is None:
        print("frames: client closed during handshake", flush=True)
        return
    magic, version, codec, width, height, xfer = struct.unpack(">6I", hello)
    print(f"frames: hello version={version} codec={codec} {width}x{height} "
          f"xfer={xfer}", flush=True)
    if magic != HELLO_MAGIC:
        print(f"frames: not a handshake: {magic:08x}", flush=True)
        return
    conn.sendall(words(0, XFER_INLINE, 0))

    stride, slice_height = width, height
    frame = bytes(stride * height * 3 // 2)
    # Format block: [0][caps][sentinel] then the eight geometry words.
    conn.sendall(words(0, CAP_FRAME_PTS, FMTDESC_SENTINEL,
                       width, height, stride, slice_height,
                       0, 0, width - 1, height - 1))

    t0 = time.time()
    units = 0
    while True:
        hdr = recv_exact(conn, 4)
        if hdr is None:
            print(f"frames: client closed after {units} units", flush=True)
            return
        size = struct.unpack(">I", hdr)[0]
        if size == 0:                      # reversible drain: nothing to emit
            continue
        body = recv_exact(conn, size)
        if body is None:
            print(f"frames: client closed mid-unit {units + 1}", flush=True)
            return
        units += 1
        # One frame per unit, named by the unit index the client sent: the
        # bridge pairs outputs with submissions by that number.
        conn.sendall(words(width, height, len(frame), units) + frame)
        print(f"frames: {time.time() - t0:7.3f}s unit {units} {size} bytes",
              flush=True)


if __name__ == "__main__":
    main()
