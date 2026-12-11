#!/bin/sh
# Both AV1 client shapes in one run, against one driver.
#
#   sh av1-clients.sh DRIVER_DIR CLIP_OR_PLANDIR [PICTURES]
#
# A VA-API AV1 decoder has two kinds of client and they hand it different bytes:
#
#   libavcodec (Firefox, mpv)  a tile group's payload alone - no OBU header, no
#                              frame header - so the driver has to rebuild the
#                              picture from the descriptor;
#   Chrome                     the whole packet as the slice buffer, one VA
#                              picture per frame header, hidden reference
#                              pictures included, with the slice parameters
#                              naming each tile's offset inside it.
#
# Round 68 is the cost of measuring only the first: xdesk14 sent a temporal
# unit's shown picture at once (which Firefox needed) and, for the second kind,
# appended a show_existing_frame to every hidden picture so that each unit would
# produce an output buffer - which moved every picture's output onto the unit
# before it.  Chrome's frames never reached its surfaces, its twelve-picture
# pipeline filled and it fell back to software.  This runs both shapes:
#
#   1. tile groups, bitstream   unit-dump.py keeps what the driver sends;
#                              av1-units-refresh.py compares it with the stream;
#   2. tile groups, throughput  va-stub-frames.py answers every unit at once and
#                              the probe syncs and exports each picture before
#                              the next one - Firefox's shape, in fps;
#   3. OBUs, bitstream          the same dump, read by av1-obu-units.py: one unit
#                              per picture, each the client's own OBU_FRAME;
#   4. OBUs, pictures           the same stub daemon, Chrome's client, waiting
#                              for every shown picture: all of them must arrive,
#                              and none may cost a drain interval;
#   5. OBUs, outputs            a daemon that answers a unit only when it shows a
#                              picture - what the vendor decoder does - and a
#                              client that reads back which picture landed in each
#                              surface: every frame the stream displays, by
#                              decoding it or through a later show_existing_frame,
#                              must produce exactly one output, its own.
#
# DRIVER_DIR is a tarball unpacked in the xdesx-gpu layout (DIR/usr/lib/aarch64-linux-gnu).
# CLIP_OR_PLANDIR is an AV1 clip in IVF form (`ffmpeg -c copy -f ivf yt480.mp4 yt480.ivf`,
# needs ffmpeg) or a directory av1-obu-plan.py already wrote.  Needs va-decode-probe
# and va-obu-client built next to this script (see the README).  Prints PASS/FAIL per
# check and exits non-zero on FAIL.
set -u
drv=${1:?driver dir}; src=${2:?clip or plan dir}; pictures=${3:-60}
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
probe=$here/va-decode-probe
obu=$here/va-obu-client
work=$here/av1-clients-out
rm -rf --one-file-system "$work"
mkdir -p "$work"

failures=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; failures=$((failures + 1)); }
note() { echo "NOTE $*"; }

# A python checker prints its own PASS/FAIL line; repeat the one it ended with.
judge() {
    tag=$1
    if grep -q '^PASS ' "$work/$tag.out"; then
        pass "$tag: $(grep '^PASS ' "$work/$tag.out" | tail -1 | cut -d' ' -f3-)"
    else
        fail "$tag: $(grep '^FAIL ' "$work/$tag.out" | tail -1 | cut -d' ' -f3-) $(sed -n '/problem(s)/p;/^  picture/p' "$work/$tag.out" | head -4 | tr '\n' ' ')"
    fi
}

for tool in python3 ffmpeg; do
    command -v "$tool" >/dev/null 2>&1 || { fail "no $tool (the plan and the unit check need it)"; exit 1; }
done
[ -x "$probe" ] || { fail "no $probe (build it, see va-decode-probe.c)"; exit 1; }
[ -x "$obu" ] || { fail "no $obu (build it, see va-obu-client.c)"; exit 1; }
[ -d "$drv/usr/lib/aarch64-linux-gnu" ] || { fail "no driver in $drv"; exit 1; }

# The plan: the descriptors a Chrome client would submit for this clip.
if [ -d "$src" ] && [ -r "$src/plan.txt" ]; then
    plan=$src
else
    plan=$work/plan
    python3 "$here/av1-obu-plan.py" "$src" "$plan" "$pictures" >"$work/plan.log" 2>&1 ||
        { fail "av1-obu-plan.py $src: $(tail -1 "$work/plan.log")"; exit 1; }
fi
pictures=$(sed -n 's/^pictures //p' "$plan/plan.txt")

lib=$drv/usr/lib/aarch64-linux-gnu
export LD_LIBRARY_PATH=$lib LIBVA_DRIVERS_PATH=$lib/dri LIBVA_DRIVER_NAME=termuxva

# One daemon fixture per run: what it does with the units is the point.
#   $1 tag  $2 stub script  $3.. stub arguments
start_daemon() {
    tag=$1; stub=$2; shift 2
    sock=$work/$tag.sock
    rm -f "$sock"
    python3 "$here/$stub" "$sock" "$@" >"$work/$tag.daemon.log" 2>&1 &
    daemon_pid=$!
    sleep 1
}
stop_daemon() {
    kill "$daemon_pid" 2>/dev/null
    wait "$daemon_pid" 2>/dev/null
}

# 1. tile groups: the units, against the stream they came from.
if ! command -v ffmpeg >/dev/null 2>&1 || [ ! -f "$src" ]; then
    note "tile-group units not compared (needs the clip itself, not a plan dir)"
else
    start_daemon tile-units unit-dump.py "$work/tile-units" 400
    TERMUX_VA_SOCKET=$sock DEC_CODEC=av1 timeout 120 "$probe" "$src" "$pictures" \
        >"$work/tile-units.probe.log" 2>&1
    stop_daemon
    python3 "$here/av1-units-refresh.py" "$src" "$work/tile-units" "$pictures" \
        >"$work/tile-units.out" 2>&1
    judge tile-units
fi

# 2. tile groups: a client that waits for every picture, against a daemon that
#    answers every unit at once - the bridge's own throughput.
start_daemon tile-frames va-stub-frames.py
TERMUX_VA_SOCKET=$sock DEC_CODEC=av1 DEC_SYNC=1 DEC_EXPORT=1 timeout 300 \
    "$probe" "$src" "$pictures" >"$work/tile-frames.probe.log" 2>&1
stop_daemon
line=$(grep 'done:' "$work/tile-frames.probe.log" | tail -1)
case $line in
*PASS*) pass "tile groups, waiting client: ${line#*: }" ;;
*)      fail "tile groups, waiting client: ${line#*: }" ;;
esac

# 3. Chrome's OBUs: one unit per picture, each the client's own OBU_FRAME and,
#    for a hidden picture the stream shows later, one show_existing_frame naming
#    the slot it refreshes.  The daemon answers each unit, so a long stream does
#    not spend the recycle interval on every surface it recycles.
UNIT_DUMP_ANSWER=1
export UNIT_DUMP_ANSWER
start_daemon obu-units unit-dump.py "$work/obu-units" "$pictures"
TERMUX_VA_SOCKET=$sock DMD_VA_LOG=1 timeout 120 "$obu" "$plan" >"$work/obu-units.client.log" 2>&1
stop_daemon
unset UNIT_DUMP_ANSWER
python3 "$here/av1-obu-units.py" "$plan" "$work/obu-units" >"$work/obu-units.out" 2>&1
judge obu-units

# 4. Chrome's OBUs: the pictures.  A driver that withholds one costs the client
#    a drain interval per picture - 5 s, and its pipeline never fills - so the
#    trace of a drain in the client's log is the failure, not a slow run.
start_daemon obu-frames va-stub-frames.py
TERMUX_VA_SOCKET=$sock DMD_VA_LOG=1 OBU_SYNC=1 OBU_EXPORT=1 timeout 300 \
    "$obu" "$plan" >"$work/obu-frames.client.log" 2>&1
stop_daemon
line=$(grep 'done:' "$work/obu-frames.client.log" | tail -1)
gap=$(sed -n 's/.*worst gap between pictures: \(.*\) ms/\1/p' "$work/obu-frames.client.log")
held=$(grep -c 'sending drain\|no frame from the decoder\|giving up' "$work/obu-frames.client.log")
case $line in
*PASS*) if [ "$held" -gt 0 ]; then
            fail "OBUs, waiting client: ${line#*: }, but the bridge waited out $held drain interval(s)"
        elif [ -n "$gap" ] && [ "${gap%%.*}" -ge 900 ]; then
            fail "OBUs, waiting client: ${line#*: }, worst gap ${gap} ms (a drain interval is 5 s)"
        else
            pass "OBUs, waiting client: ${line#*: }, worst gap ${gap} ms"
        fi ;;
*)      fail "OBUs, waiting client: ${line#*: } (log $work/obu-frames.client.log)" ;;
esac

# 5. Chrome's OBUs: the frames the stream shows.  A daemon that answers only the
#    units that show something is the vendor decoder's own behaviour - a hidden
#    picture produces no output buffer - and the client reads back which unit's
#    frame landed in each surface.  Every picture the stream displays, decoded
#    here or shown later by a show_existing_frame, must produce exactly one
#    output, its own: that is what round 75 fixed and round 68 broke, and half of
#    a YouTube stream's shown frames come through show_existing.
start_daemon obu-outputs va-stub-shown.py
TERMUX_VA_SOCKET=$sock DMD_VA_LOG=1 OBU_SYNC=1 OBU_STAMP=1 timeout 300 \
    "$obu" "$plan" >"$work/obu-outputs.client.log" 2>&1
stop_daemon
line=$(sed -n 's/^ *[0-9.]* ms: \(outputs: .*\)/\1/p' "$work/obu-outputs.client.log" | tail -1)
case $line in
*PASS*) pass "OBUs, every displayed picture: ${line#outputs: }" ;;
*)      fail "OBUs, every displayed picture: ${line:-no summary} $(sed -n 's/^ *[0-9.]* ms: *//p' \
            "$work/obu-outputs.client.log" | grep -E 'no output|another unit' | head -2 | tr '\n' ' ')" ;;
esac

if [ "$failures" -gt 0 ]; then
    echo "$failures check(s) failed; logs in $work"
    exit 1
fi
echo "both client shapes pass; logs in $work"
