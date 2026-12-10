#!/usr/bin/env python3
"""Are the units a Chrome-shaped AV1 client gets back its own OBUs, one per picture?

    av1-obu-units.py PLANDIR UNITSDIR

The companion of av1-obu-plan.py: it reads the plan a va-obu-client run was
given, the units that run's daemon captured (unit-dump.py), and the clip's
packets, and checks - picture by picture - that

  * there is one unit per picture, in the same order (a picture dropped,
    duplicated or merged is a unit count that does not match);
  * every unit is a temporal delimiter followed by the picture's own frame OBU,
    byte for byte as it came out of the clip, because a client that hands its
    own OBUs over must be forwarded and not rebuilt;
  * the only OBU that may precede it is the sequence header, and only on the
    picture that carries one.

What it catches is a driver that "helps": appending a show_existing_frame to a
hidden picture to make it produce an output buffer (round 68 - the appended OBU
also took the unit's output away from the picture that owned it), rebuilding a
header from a descriptor that no longer matches, or dropping a hidden picture.

Prints PASS/FAIL per run and exits non-zero on FAIL.
"""
import glob
import os
import struct
import sys

TEMPORAL_DELIMITER = 2
SEQUENCE_HEADER = 1
FRAME_OBUS = (3, 6)


def obu_type(buf, at):
    """(type, next OBU offset) of the OBU that starts at `at`, or (None, at)."""
    if at + 1 > len(buf):
        return None, at
    header = buf[at]
    pos = at + 1
    if header & 0x80:                        # forbidden bit
        return None, at
    kind = (header >> 3) & 15
    if header & 4:                           # extension
        pos += 1
    size = len(buf) - pos
    if header & 2:                           # has_size_field
        size = shift = 0
        while pos < len(buf):
            b = buf[pos]
            pos += 1
            size |= (b & 127) << shift
            shift += 7
            if not b & 128:
                break
    return kind, pos + size


def plan_read(path):
    pictures = []
    with open(path) as f:
        for line in f:
            if not line.startswith("PIC "):
                continue
            field = line.split()
            # PIC show type order primary refresh tclog2 trlog2 pkt_off
            #     pkt_len tiles obu_off obu_len ref[7] tile(off len)...
            pictures.append(dict(show=int(field[1]), type=int(field[2]),
                                 packet_offset=int(field[8]),
                                 packet_length=int(field[9]),
                                 obu_offset=int(field[11]),
                                 obu_length=int(field[12])))
    return pictures


def main():
    if len(sys.argv) < 3:
        raise SystemExit("av1-obu-units.py PLANDIR UNITSDIR")
    plandir, unitdir = sys.argv[1], sys.argv[2]
    pictures = plan_read(os.path.join(plandir, "plan.txt"))
    with open(os.path.join(plandir, "blob.bin"), "rb") as f:
        blob = f.read()
    units = [open(u, "rb").read()
             for u in sorted(glob.glob(os.path.join(unitdir, "unit-*.bin")))]

    name = os.path.basename(unitdir.rstrip("/"))
    problems = []
    if len(units) != len(pictures):
        problems.append("%d units for %d pictures" % (len(units), len(pictures)))

    for k, (pic, unit) in enumerate(zip(pictures, units)):
        packet = blob[pic["packet_offset"]:pic["packet_offset"] + pic["packet_length"]]
        own = packet[pic["obu_offset"]:pic["obu_offset"] + pic["obu_length"]]
        if not unit.startswith(b"\x12\x00"):
            problems.append("picture %d: no temporal delimiter" % k)
            continue
        rest = unit[2:]
        if not rest.endswith(own):
            kind = obu_type(rest, 0)[0] if rest else None
            problems.append("picture %d (%s): unit is not its frame OBU (%d bytes,"
                            " first OBU type %s)" % (k, "shown" if pic["show"] else "hidden",
                                                     len(rest), kind))
            continue
        lead = rest[:len(rest) - len(own)]
        if lead:
            kind, end = obu_type(lead, 0)
            if kind != SEQUENCE_HEADER or end != len(lead):
                problems.append("picture %d: unit carries %d extra bytes before the"
                                " frame OBU (first OBU type %s)" % (k, len(lead), kind))

    print("%s: %d units for %d pictures, %d problem(s)"
          % (name, len(units), len(pictures), len(problems)))
    for p in problems[:10]:
        print("  " + p)
    ok = not problems
    print("%s %s: %s" % ("PASS" if ok else "FAIL", name,
                         "every unit is the client's own OBU" if ok else "see above"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
