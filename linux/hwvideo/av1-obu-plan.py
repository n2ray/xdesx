#!/usr/bin/env python3
"""The AV1 descriptors a Chrome client submits for a clip, as a plan a VA client can replay.

    av1-obu-plan.py SRC.ivf OUTDIR

Chrome's AV1 decoder (media/gpu/av1_decoder.cc) submits one VA picture per frame
header of the stream - hidden reference pictures included - with the *whole
packet* as its slice buffer and one slice parameter per tile, each naming its
tile by an offset inside that buffer.  libavcodec's VA-API path (Firefox, mpv)
submits a tile group's payload alone.  Those are the two client shapes the
driver must both decode, and this writes everything the first one says:

    OUTDIR/blob.bin    the clip's packets, back to back
    OUTDIR/plan.txt    one line per picture: its frame header's fields, the
                       packet it belongs to, its own frame OBU, its tiles

The frame headers come from ffmpeg's trace_headers, which parses them exactly.
The OBU layout, the packet boundaries and the frame OBU of each picture are read
here (an OBU header is four bits of type and a LEB128 size).  One IVF packet is
one temporal unit; its frame OBUs and this stream's frame headers are paired in
order, show_existing_frame included, because that is what Chrome parses per
packet.

The tiles are a uniform split of the frame OBU's payload.  A client that hands
its own OBUs over is never rebuilt - the bridge forwards the OBU_FRAME the slice
offsets point into - so all the offsets have to do is place the picture inside
its OBU and cover it.  A picture the bridge *did* rebuild from such offsets
would fail its own bitstream check loudly, which is the right way to find out.

Needs ffmpeg (trace_headers) and python3; runs on the host or in the guest.
"""
import os
import re
import struct
import subprocess
import sys

FIELD = re.compile(r"\]\s+(\d+)\s+(\S+)\s+([01.]+)\s*=\s*(-?\d+)")
SECTIONS = ("Frame Header", "Frame Header OBU", "Frame OBU")
FRAME_OBUS = (3, 6)          # OBU_FRAME_HEADER, OBU_FRAME


def frame_headers(path):
    """Every frame header of the stream, in decode order, as {field: value}."""
    p = subprocess.run(["ffmpeg", "-v", "trace", "-f", "ivf", "-i", path,
                        "-c", "copy", "-bsf:v", "trace_headers", "-f", "null", "-"],
                       capture_output=True, text=True)
    out, cur = [], None
    for line in p.stderr.splitlines():
        if not line.startswith("[trace_headers"):
            continue
        body = line.split("] ", 1)[1] if "] " in line else ""
        if any(body.startswith(s) for s in SECTIONS):
            cur = {}
            out.append(cur)
            continue
        if body.startswith("Tile Group"):
            cur = None
            continue
        m = FIELD.search(line)
        if m and cur is not None:
            cur.setdefault(m.group(2), m.group(4))
    return out


def obus(buf):
    """(type, obu_start, payload_start, payload_size) for every OBU of a packet."""
    out, pos = [], 0
    while pos < len(buf):
        start = pos
        header = buf[pos]
        pos += 1
        if header & 0x80:
            raise SystemExit("av1-obu-plan: forbidden OBU bit set at %d" % start)
        kind = (header >> 3) & 15
        if header & 4:                       # obu_extension_flag
            pos += 1
        size = len(buf) - pos                # no size field: to the packet's end
        if header & 2:                       # obu_has_size_field
            size = shift = 0
            while True:
                b = buf[pos]
                pos += 1
                size |= (b & 127) << shift
                shift += 7
                if not b & 128:
                    break
        if pos + size > len(buf):
            raise SystemExit("av1-obu-plan: OBU at %d overruns its packet" % start)
        out.append((kind, start, pos, size))
        pos += size
    return out


def ivf_packets(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"DKIF":
        raise SystemExit("av1-obu-plan: %s is not an IVF file" % path)
    width, height = struct.unpack_from("<HH", data, 12)
    packets, pos = [], 32
    while pos + 12 <= len(data):
        size = struct.unpack_from("<I", data, pos)[0]
        pos += 12
        packets.append(data[pos:pos + size])
        pos += size
    return width, height, packets


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__.split("\n")[2].strip())
    src, outdir = sys.argv[1], sys.argv[2]
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else 10 ** 6

    width, height, packets = ivf_packets(src)
    headers = frame_headers(src)
    layout = [obus(packet) for packet in packets]
    frames = [(pi, start, payload, size)
              for pi, obus_of_packet in enumerate(layout)
              for kind, start, payload, size in obus_of_packet
              if kind in FRAME_OBUS]
    if len(frames) != len(headers):
        raise SystemExit("av1-obu-plan: %d frame OBUs but %d frame headers"
                         % (len(frames), len(headers)))

    offsets, at = [], 0
    for packet in packets:
        offsets.append(at)
        at += len(packet)

    pictures = []
    for (pi, obu_start, payload_start, payload_len), hdr in zip(frames, headers):
        if hdr.get("show_existing_frame") == "1":
            continue
        if len(pictures) >= limit:
            break
        pictures.append(dict(
            show=hdr.get("show_frame", "0"), type=hdr.get("frame_type", "0"),
            order=hdr.get("order_hint", "0"),
            primary=hdr.get("primary_ref_frame", "0"),
            refresh=hdr.get("refresh_frame_flags", "0"),
            tclog2=hdr.get("tile_cols_log2", "0"),
            trlog2=hdr.get("tile_rows_log2", "0"),
            refs=[hdr.get("ref_frame_idx[%d]" % i, "0") for i in range(7)],
            packet=pi, obu_start=obu_start,
            obu_len=payload_start + payload_len - obu_start,
            payload_start=payload_start, payload_len=payload_len,
            tiles=(1 << int(hdr.get("tile_cols_log2", "0"))) *
                  (1 << int(hdr.get("tile_rows_log2", "0")))))

    os.makedirs(outdir, exist_ok=True)
    with open(os.path.join(outdir, "blob.bin"), "wb") as f:
        f.write(b"".join(packets))
    with open(os.path.join(outdir, "plan.txt"), "w") as f:
        f.write("# obu plan: %s\n" % os.path.basename(src))
        f.write("size %d %d\n" % (width, height))
        f.write("pictures %d\n" % len(pictures))
        for p in pictures:
            step = p["payload_len"] // p["tiles"]
            tiles = " ".join(
                "%d %d" % (p["payload_start"] + i * step,
                           step if i + 1 < p["tiles"] else
                           p["payload_len"] - i * step)
                for i in range(p["tiles"]))
            f.write("PIC %s %s %s %s %s %s %s %d %d %d %d %d %s %s\n" % (
                p["show"], p["type"], p["order"], p["primary"], p["refresh"],
                p["tclog2"], p["trlog2"],
                offsets[p["packet"]], len(packets[p["packet"]]), p["tiles"],
                p["obu_start"], p["obu_len"], " ".join(p["refs"]), tiles))
    print("%s: %d pictures of %d packets -> %s (%.1f kB blob)"
          % (src, len(pictures), len(packets), outdir,
             sum(len(p) for p in packets) / 1024.0))


if __name__ == "__main__":
    main()
