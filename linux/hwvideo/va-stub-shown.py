#!/usr/bin/env python3
"""A termux-va daemon that answers a unit with a frame only when it shows one.

The other fixtures answer every unit (va-stub-frames.py), answer nothing
(va-stub-daemon.py), or keep the units (unit-dump.py).  None of them can catch
the difference this one is for: the vendor decoder produces an output buffer for
a picture the stream *shows* and for nothing else, so a hidden reference picture
- which the encoder shows later through a show_existing_frame - reaches the
client's surface only if the bridge makes it come back.  A daemon that answers
every unit hides that completely; this one behaves like the decoder.

    python3 va-stub-shown.py SOCKET
    TERMUX_VA_SOCKET=SOCKET OBU_SYNC=1 OBU_STAMP=1 va-obu-client PLANDIR

The frame it invents is a flat NV12 of the size the handshake announced, with
two words stamped into the top-left of the luma plane: the unit index it is
answering (as the daemon's own PTS counting, starting at 1) and STAMP_MAGIC.
va-obu-client reads them back with OBU_STAMP=1, so "the surface of picture k
holds picture k" is a measurement, not an assumption - and a mis-numbered output
(the frame recorded for the unit before it) is visible as the wrong number.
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
STAMP_MAGIC = 0x58444553          # "XDES"

FRAME_OBUS = (3, 6)               # OBU_FRAME_HEADER, OBU_FRAME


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


def obus(unit):
    """(type, payload_start, payload_len) for every OBU of one unit."""
    out, pos = [], 0
    while pos < len(unit):
        header = unit[pos]
        pos += 1
        kind = (header >> 3) & 15
        if header & 4:
            pos += 1
        size = len(unit) - pos
        if header & 2:
            size = shift = 0
            while pos < len(unit):
                b = unit[pos]
                pos += 1
                size |= (b & 127) << shift
                shift += 7
                if not b & 128:
                    break
        if pos + size > len(unit):
            return out
        out.append((kind, pos, size))
        pos += size
    return out


def shows(unit):
    """Does this unit show a picture?  A frame header's first bits are
    show_existing_frame, frame_type(2) and show_frame."""
    for kind, start, size in obus(unit):
        if kind not in FRAME_OBUS or not size:
            continue
        first = unit[start]
        if first & 0x80 or first & 0x10:
            return True
    return False


def main():
    path = sys.argv[1]
    if os.path.exists(path):
        os.unlink(path)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(path)
    srv.listen(8)
    print(f"shown: listening on {path}", flush=True)
    conn, _ = srv.accept()
    hello = recv_exact(conn, 24)
    if hello is None:
        print("shown: client closed during handshake", flush=True)
        return
    magic, version, codec, width, height, xfer = struct.unpack(">6I", hello)
    print(f"shown: hello version={version} codec={codec} {width}x{height} "
          f"xfer={xfer}", flush=True)
    if magic != HELLO_MAGIC:
        print(f"shown: not a handshake: {magic:08x}", flush=True)
        return
    conn.sendall(words(0, XFER_INLINE, 0))

    stride, slice_height = width, height
    frame = bytearray(stride * height * 3 // 2)
    # Format block: [0][caps][sentinel] then the eight geometry words.
    conn.sendall(words(0, CAP_FRAME_PTS, FMTDESC_SENTINEL,
                       width, height, stride, slice_height,
                       0, 0, width - 1, height - 1))

    t0 = time.time()
    units = answered = 0
    while True:
        hdr = recv_exact(conn, 4)
        if hdr is None:
            print(f"shown: client closed after {units} units, {answered} "
                  f"answered", flush=True)
            return
        size = struct.unpack(">I", hdr)[0]
        if size == 0:                      # reversible drain: nothing to emit
            continue
        body = recv_exact(conn, size)
        if body is None:
            print(f"shown: client closed mid-unit {units + 1}", flush=True)
            return
        units += 1
        if not shows(body):
            print(f"shown: {time.time() - t0:7.3f}s unit {units} {size} bytes "
                  f"hidden, no frame", flush=True)
            continue
        stamp = words(units, STAMP_MAGIC)
        frame[0:len(stamp)] = stamp
        conn.sendall(words(width, height, len(frame), units) + bytes(frame))
        answered += 1
        print(f"shown: {time.time() - t0:7.3f}s unit {units} {size} bytes "
              f"shown", flush=True)


if __name__ == "__main__":
    main()
