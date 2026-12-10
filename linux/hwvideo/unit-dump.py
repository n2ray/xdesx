#!/usr/bin/env python3
"""Dump every access unit a VA client submits, then leave: the fixture half of
the round-49 check that the AV1 units the bridge builds are a real bitstream.

    python3 unit-dump.py SOCKET UNITDIR [MAXUNITS]

It answers the handshake exactly like the daemon (24-byte hello, status reply)
and then writes each unit to UNITDIR/unit-NNN.bin.  A client that fails before
its first unit writes nothing - which is the failure this round started from.
"""
import os
import socket
import struct
import sys

HELLO_MAGIC = 0x444D4400
XFER_INLINE = 0


def main():
    path, outdir = sys.argv[1], sys.argv[2]
    want = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    os.makedirs(outdir, exist_ok=True)
    if os.path.exists(path):
        os.unlink(path)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(path)
    srv.listen(8)
    print(f"dump: listening on {path}", flush=True)
    conn, _ = srv.accept()
    hello = b""
    while len(hello) < 24:
        d = conn.recv(24 - len(hello))
        if not d:
            print("dump: client closed during handshake", flush=True)
            return
        hello += d
    magic, version, codec, width, height, xfer = struct.unpack(">6I", hello)
    print(f"dump: hello version={version} codec={codec} {width}x{height} xfer={xfer}", flush=True)
    if magic != HELLO_MAGIC:
        print(f"dump: not a handshake: {magic:08x}", flush=True)
        return
    conn.sendall(struct.pack(">3I", 0, XFER_INLINE, 0))
    print("dump: handshake answered", flush=True)

    units = 0
    while units < want:
        hdr = b""
        while len(hdr) < 4:
            d = conn.recv(4 - len(hdr))
            if not d:
                print(f"dump: client closed after {units} units", flush=True)
                return
            hdr += d
        sz = struct.unpack(">I", hdr)[0]
        if sz == 0:
            print(f"dump: drain request after {units} units", flush=True)
            continue
        body = b""
        while len(body) < sz:
            d = conn.recv(min(65536, sz - len(body)))
            if not d:
                print(f"dump: client closed mid-unit {units + 1}", flush=True)
                return
            body += d
        units += 1
        with open(os.path.join(outdir, f"unit-{units:03d}.bin"), "wb") as f:
            f.write(body)
        print(f"dump: unit {units} {sz} bytes", flush=True)
    print(f"dump: {units} units written to {outdir}", flush=True)
    conn.close()


if __name__ == "__main__":
    main()
