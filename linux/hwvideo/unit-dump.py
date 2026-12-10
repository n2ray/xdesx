#!/usr/bin/env python3
"""Dump every access unit a VA client submits, then leave: the fixture half of
the round-49 check that the AV1 units the bridge builds are a real bitstream.

    python3 unit-dump.py SOCKET UNITDIR [MAXUNITS]

It answers the handshake exactly like the daemon (24-byte hello, status reply)
and then writes each unit to UNITDIR/unit-NNN.bin.  A client that fails before
its first unit writes nothing - which is the failure this round started from.

Each unit is also answered with a frame when UNIT_DUMP_ANSWER is set, as the
daemon would.  The units are what is being looked at, but a client whose
pictures are never answered waits out the bridge's surface-recycle interval on
every surface it reuses - minutes over a 975-picture stream (round 75).  The
rebuild path's own check runs without it: that path infers a picture's
refresh from the surface identity of two descriptors, so a fixture's answers
change the surfaces the client recycles and with them what the check reads.
"""
import os
import socket
import struct
import sys

HELLO_MAGIC = 0x444D4400
XFER_INLINE = 0
FMTDESC_SENTINEL = 0xFFFFFFFF
CAP_FRAME_PTS = 0x00000001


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
    answer = bool(os.environ.get("UNIT_DUMP_ANSWER"))
    stride, slice_height = width, height
    if answer:
        conn.sendall(struct.pack(">I", 0) + struct.pack(">II", CAP_FRAME_PTS, FMTDESC_SENTINEL) +
                     struct.pack(">8I", width, height, stride, slice_height,
                                 0, 0, width - 1, height - 1))
    print("dump: handshake answered", flush=True)

    frame = bytes(stride * height * 3 // 2)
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
        if answer:
            conn.sendall(struct.pack(">4I", width, height, len(frame), units) + frame)
        print(f"dump: unit {units} {sz} bytes", flush=True)
    print(f"dump: {units} units written to {outdir}", flush=True)
    conn.close()


if __name__ == "__main__":
    main()
