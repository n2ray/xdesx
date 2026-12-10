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
    picture that carries one;
  * a hidden picture ends with one more OBU - a show_existing_frame naming the
    slot that picture refreshes - when the stream displays it later (round 75:
    without it the decoder answers nothing, the client's surface for the picture
    stays empty, and a third of a YouTube stream's shown frames render the
    previous picture).  The slot is checked against the stream's own
    refresh_frame_flags, so a frame naming the wrong slot fails here instead of
    showing a stale picture on the desktop.

What it catches is a driver that "helps": an appended show_existing_frame whose
output was recorded one unit off (round 68), a frame naming a slot the picture
did not refresh, a hidden picture forwarded with nothing to show it, rebuilding a
header from a descriptor that no longer matches, or dropping a hidden picture.

Prints PASS/FAIL per run and exits non-zero on FAIL.
"""
import glob
import os
import struct
import sys

TEMPORAL_DELIMITER = 2
SEQUENCE_HEADER = 1
FRAME_HEADER = 3
FRAME_OBUS = (3, 6)


def obu_type(buf, at):
    """(type, payload offset, next OBU offset) of the OBU at `at`."""
    if at + 1 > len(buf):
        return None, at, at
    header = buf[at]
    pos = at + 1
    if header & 0x80:                        # forbidden bit
        return None, at, at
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
    if pos + size > len(buf):
        return None, at, at
    return kind, pos, pos + size


def plan_read(path):
    pictures = []
    with open(path) as f:
        for line in f:
            if not line.startswith("PIC "):
                continue
            field = line.split()
            # PIC show type order primary refresh tclog2 trlog2 pkt_off
            #     pkt_len tiles obu_off obu_len displayed ref[7] tile(off len)...
            pictures.append(dict(show=int(field[1]), type=int(field[2]),
                                 refresh=int(field[5]),
                                 packet_offset=int(field[8]),
                                 packet_length=int(field[9]),
                                 obu_offset=int(field[11]),
                                 obu_length=int(field[12]),
                                 displayed=int(field[13])))
    return pictures


def show_existing_slot(obu):
    """frame_to_show_map_idx of a show_existing_frame OBU_FRAME_HEADER."""
    kind, payload, _ = obu_type(obu, 0)
    if kind != FRAME_HEADER or payload >= len(obu):
        return None
    b = obu[payload]
    if not b & 0x80:                         # show_existing_frame
        return None
    return (b >> 4) & 7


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

    shown_after = 0
    for k, (pic, unit) in enumerate(zip(pictures, units)):
        packet = blob[pic["packet_offset"]:pic["packet_offset"] + pic["packet_length"]]
        own = packet[pic["obu_offset"]:pic["obu_offset"] + pic["obu_length"]]
        label = "%s" % ("shown" if pic["show"] else "hidden")
        if not unit.startswith(b"\x12\x00"):
            problems.append("picture %d: no temporal delimiter" % k)
            continue
        # The unit as OBUs: [sequence header] + the picture's own frame OBU
        # + [show_existing_frame].
        obus, pos = [], 2
        while pos < len(unit):
            kind, payload, end = obu_type(unit, pos)
            if kind is None or end <= pos:
                problems.append("picture %d: unit is not a chain of OBUs" % k)
                break
            obus.append((kind, pos, payload, end))
            pos = end
        else:
            if obus and obus[0][0] == SEQUENCE_HEADER:
                obus = obus[1:]
            if not obus or obus[0][0] not in FRAME_OBUS:
                problems.append("picture %d (%s): no frame OBU" % (k, label))
                continue
            kind, start, _payload, end = obus[0]
            if unit[start:end] != own:
                problems.append("picture %d (%s): unit is not its frame OBU "
                                "(%d bytes, first OBU type %s)"
                                % (k, label, len(unit) - 2, kind))
                continue
            tail = obus[1:]
            slot = show_existing_slot(unit[tail[0][1]:tail[0][3]]) if tail else None
            if len(tail) > 1:
                problems.append("picture %d (%s): %d OBUs after the frame"
                                % (k, label, len(tail)))
            elif tail and slot is None:
                problems.append("picture %d (%s): %d bytes appended that are not "
                                "a show_existing_frame"
                                % (k, label, sum(t[3] - t[1] for t in tail)))
            elif tail:
                want = (pic["refresh"] & -pic["refresh"]).bit_length() - 1
                if pic["show"] or pic["type"] != 1 or not pic["refresh"]:
                    problems.append("picture %d (%s): a show_existing_frame for a "
                                    "picture that is not a hidden inter picture"
                                    % (k, label))
                elif slot != want:
                    problems.append("picture %d: show_existing_frame names slot "
                                    "%d, but the picture refreshes slot %d"
                                    % (k, slot, want))
                else:
                    shown_after += 1
            elif not pic["show"] and pic["displayed"]:
                problems.append("picture %d (hidden, displayed later): the unit "
                                "asks for no output, so its surface stays empty"
                                % k)

    print("%s: %d units for %d pictures, %d with a show_existing_frame, "
          "%d problem(s)" % (name, len(units), len(pictures), shown_after,
                             len(problems)))
    for p in problems[:10]:
        print("  " + p)
    ok = not problems and pictures
    print("%s %s: %s" % ("PASS" if ok else "FAIL", name,
                         "every unit is the client's own OBU, and every "
                         "displayed picture asks for its output" if ok
                         else "see above"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
