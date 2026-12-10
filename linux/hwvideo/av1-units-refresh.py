#!/usr/bin/env python3
"""Do the rebuilt units carry the encoder's own refreshes?

    av1-units-refresh.py SRC.ivf UNITS_DIR [PICTURES]

The units av1-units.sh captured, picture by picture against the stream they came
from.  Two things are compared, and both are what a decoder's reference slots
end up as:

  * the fields of every unit are the encoder's fields of that picture.  Two are
    expected to differ: show_frame (a hidden reference is submitted shown, so
    MediaCodec produces the output the client needs) and refresh_frame_flags
    (see below);
  * the refresh.  The picture that closes a temporal unit is submitted before
    the map that names the slots it fills exists, so it goes out with refresh 0
    and the same picture follows once more - hidden, so it adds no output -
    carrying the encoder's own refresh_frame_flags.  Every other picture is
    submitted with the encoder's mask directly.  A shown inter picture whose
    refresh never arrives would leave the decoder's slots one picture behind, so
    this script fails on it.

Prints PASS/FAIL per run and exits non-zero on FAIL.
"""
import glob
import os
import re
import subprocess
import sys

FIELD = re.compile(r"\]\s+(\d+)\s+(\S+)\s+([01.]+)\s*=\s*(-?\d+)")
SECTIONS = ("Frame Header", "Frame Header OBU", "Frame OBU")
# Fields a rebuilt header may state differently, none of them about the
# reference state this check is for:
#   show_frame/showable_frame - the bridge submits a hidden reference shown, so
#                               MediaCodec produces the output the client needs;
#   refresh_frame_flags       - what this check verifies, compared separately;
#   zero_bit, lr_*, frame_restoration_type, tile_size_bytes_minus1 - the rebuilt
#                               sequence header advertises restoration and warped
#                               motion (round 54), so a frame header carries
#                               restoration parameters the encoder's does not
#                               (all RESTORE_NONE), and the tile size field is
#                               written at the width the sizes fit.
ALLOWED = ("show_frame", "showable_frame", "refresh_frame_flags", "zero_bit",
           "tile_size_bytes_minus1")

# Fields the client's descriptor states differently from the stream, which the
# rebuild therefore writes as the descriptor says: the 854x480 key frame's
# force_integer_mv and the 1080p clip's allow_warped_motion are the two round 58
# found.  Reported, not failed - they are the client's values, not the bridge's.
DESCRIPTOR = ("force_integer_mv", "allow_warped_motion")


def allowed(name):
    return name in ALLOWED or name.startswith("lr_") or \
        name.startswith("frame_restoration_type")


def pictures(path, fmt):
    p = subprocess.run(["ffmpeg", "-v", "trace", "-f", fmt, "-i", path,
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
    return [f for f in out if f.get("show_existing_frame") != "1"]


def mask(f):
    """The encoder's refresh_frame_flags, including the ones it does not code."""
    if f.get("frame_type") == "0" and f.get("show_frame") == "1":
        return 0xff
    return int(f.get("refresh_frame_flags", "0"))


def diff(a, b):
    """Field differences that are the bridge's own, and the client's two."""
    names = [n for n in list(b) + [x for x in a if x not in b]
             if not allowed(n)]
    mine, theirs = [], []
    for n in names:
        if a.get(n) == b.get(n):
            continue
        entry = (n, b.get(n), a.get(n))
        (theirs if n in DESCRIPTOR else mine).append(entry)
    return mine, theirs


def main():
    src_path, udir = sys.argv[1], sys.argv[2]
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else 10 ** 6
    src = pictures(src_path, "ivf")[:limit]

    blob = udir.rstrip("/") + ".obu"
    with open(blob, "wb") as fh:
        for u in sorted(glob.glob(os.path.join(udir, "unit-*.bin"))):
            fh.write(open(u, "rb").read())
    ours = pictures(blob, "obu")
    os.unlink(blob)

    name = os.path.basename(udir.rstrip("/"))
    problems, notes, refreshes, count = [], [], 0, 0
    i = j = 0
    while i < len(src) and j < len(ours):
        a, u = src[i], ours[j]
        mine, theirs = diff(a, u)
        if mine:
            problems.append(f"picture {i}: {mine[:3]}")
        notes += [f"picture {i}: {t[0]} {t[1]} (stream {t[2]})" for t in theirs]
        deferred = (a.get("show_frame") == "1" and a.get("frame_type") != "0"
                    and mask(u) != mask(a))
        if not deferred:
            if mask(u) != mask(a):
                problems.append(f"picture {i}: refresh {mask(u):02x}, the "
                                f"encoder wrote {mask(a):02x}")
            j += 1
        else:
            r = ours[j + 1] if j + 1 < len(ours) else None
            if not r or r.get("show_frame") != "0" or mask(r) != mask(a):
                problems.append(f"picture {i}: sent with refresh {mask(u):02x} "
                                f"and no hidden submission carrying the "
                                f"encoder's {mask(a):02x}")
                j += 1
            else:
                mine, theirs = diff(a, r)
                if mine:
                    problems.append(f"picture {i} (refresh): {mine[:3]}")
                notes += [f"picture {i}: {t[0]} {t[1]} (stream {t[2]})"
                          for t in theirs]
                refreshes += 1
                j += 2
        count += 1
        i += 1

    print(f"{name}: {count} pictures from {len(ours)} units, "
          f"{refreshes} refreshes sent after the frame, "
          f"{len(problems)} problem(s)")
    for p in problems[:10]:
        print("  " + p)
    for p in notes[:3]:
        print("  NOTE " + p)
    ok = not problems and count > 0
    print(f"{'PASS' if ok else 'FAIL'} {name}: "
          f"{'every unit carries the encoder\'s own refreshes' if ok else 'see above'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
