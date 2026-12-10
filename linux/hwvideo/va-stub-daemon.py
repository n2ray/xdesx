#!/usr/bin/env python3
"""A termux-va daemon that never answers: the client-side failure case, as a fixture.

It completes the handshake exactly as the daemon does (same 24-byte request, same reply), reads the access units the
client sends and counts them - and never sends a format descriptor or a frame back.  That is what a decoder that
cannot handle a stream looks like from the client's side, and the point of the test is that the client FAILS (so mpv
falls back to software) instead of waiting forever.

    python3 va-stub-daemon.py SOCKET
    TERMUX_VA_SOCKET=SOCKET va-decode-probe clip.mp4 3      # see va-decode-probe.c

The transport it grants is inline (no shared-memory pool): the client accepts what the daemon grants, and one socket
is enough to exercise the unit path that the withheld-picture bug lived in.
"""
import os
import socket
import struct
import sys
import time

HELLO_MAGIC = 0x444D4400
XFER_INLINE = 0


def main():
    path = sys.argv[1]
    if os.path.exists(path):
        os.unlink(path)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(path)
    srv.listen(8)
    print(f"stub: listening on {path}", flush=True)
    conn, _ = srv.accept()
    hello = b""
    while len(hello) < 24:
        d = conn.recv(24 - len(hello))
        if not d:
            print("stub: client closed during handshake", flush=True)
            return
        hello += d
    magic, version, codec, width, height, xfer = struct.unpack(">6I", hello)
    print(f"stub: hello version={version} codec={codec} {width}x{height} xfer={xfer}", flush=True)
    if magic != HELLO_MAGIC:
        print(f"stub: not a handshake: {magic:08x}", flush=True)
        return
    # status 0, actual transport inline, no endpoint extension
    conn.sendall(struct.pack(">3I", 0, XFER_INLINE, 0))
    print("stub: handshake answered, no format descriptor from here on", flush=True)

    t0 = time.time()
    units = 0
    while True:
        hdr = b""
        while len(hdr) < 4:
            d = conn.recv(4 - len(hdr))
            if not d:
                print(f"stub: client closed after {units} units", flush=True)
                return
            hdr += d
        sz = struct.unpack(">I", hdr)[0]
        if sz == 0:
            print(f"stub: drain request after {units} units", flush=True)
            continue
        body = b""
        while len(body) < sz:
            d = conn.recv(min(65536, sz - len(body)))
            if not d:
                print(f"stub: client closed mid-unit {units + 1}", flush=True)
                return
            body += d
        units += 1
        print(f"stub: {time.time() - t0:7.2f}s unit {units} {sz} bytes", flush=True)


if __name__ == "__main__":
    main()
