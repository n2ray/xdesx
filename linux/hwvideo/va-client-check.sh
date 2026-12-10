#!/bin/sh
# va-client-check.sh: the VA-API client half of hardware video, without a display and without the decoder daemon.
#
# Round 44's bug was not the daemon: the bridge held the first access units of a portrait H.264 clip in hand, mpv
# mapped frame 1 (ffmpeg's dmabuf interop syncs with vaSyncSurface first), and waited for a picture that had never
# been submitted - forever, in a window that could not be closed.  This checks the two halves of that invariant with
# a stub daemon that completes the handshake and never answers (va-stub-daemon.py, the daemon's own protocol):
#
#   a) an access unit the client gives the driver reaches the daemon (nothing is withheld)
#   b) a picture that never arrives makes the wait FAIL, it does not last forever
#   c) plain decoding (no per-frame sync) still produces frames and submits units
#
# Run it over SSH or in the desktop terminal (no X needed).  It needs the probe and libavcodec's headers:
#
#   mkdir -p ~/cbt/r44 && cd ~/cbt/r44
#   tar xzf ffinc.tgz -C inc            # libavcodec/libavformat/libavutil headers from a matching distribution
#   gcc -O1 -g -o va-decode-probe va-decode-probe.c -I inc -l:libavformat.so.62 -l:libavcodec.so.62 \
#       -l:libavutil.so.60 -lva
#
# usage: va-client-check.sh [clip.mp4]          (~/cbt/r44/portrait.mp4 by default; a 720x1280 H.264 clip)
#
# An AV1 clip is the round-49 case: libavcodec's AV1 VA-API path hands the driver a tile group's payload rather than
# OBUs, and a driver that only understands the OBU shape reports 0 units here (Mesa xdesk9 and older).  Pass an
# ordinary AV1 mp4 - decoded by the native decoder, which is the one a VA client gets (va-decode-probe.c picks it).
set -u
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
work=${WORK:-$HOME/cbt/r44}
clip=${1:-$work/portrait.mp4}
probe=$work/va-decode-probe
stub=$here/va-stub-daemon.py
[ -r "$stub" ] || stub=$work/va-stub-daemon.py
fail=0
shape_rc=0

[ -x "$probe" ] || { echo "NOTE no $probe (build it as in this file's header)"; exit 2; }
[ -r "$clip" ] || { echo "FAIL no clip at $clip"; exit 1; }
[ -r "$stub" ] || { echo "FAIL no va-stub-daemon.py next to this script or in $work"; exit 1; }

# run_shape NAME NFRAMES: decode against a stub that never answers; sets shape_rc and $work/NAME-*.log
# $SYNC=1 wraps the probe the way mpv does (vaSyncSurface before every map).
run_shape() {
    name=$1; shift
    rm -f "$work/$name.sock"
    python3 "$stub" "$work/$name.sock" > "$work/$name-stub.log" 2>&1 &
    stubpid=$!
    sleep 1
    syncenv=""
    [ "${SYNC:-}" = 1 ] && syncenv=DEC_SYNC=1
    start=$(date +%s)
    TERMUX_VA_SOCKET=$work/"$name".sock timeout 40 env $syncenv "$probe" "$clip" "$@" > "$work/$name-probe.log" 2>&1
    shape_rc=$?
    echo "$name: rc=$shape_rc after $(( $(date +%s) - start ))s, units seen: $(grep -c 'unit [0-9]' "$work/$name-stub.log")"
    kill $stubpid 2>/dev/null
    wait $stubpid 2>/dev/null
}

# a) and b): mpv's shape - every frame mapped (synced) before the next access unit is fed
SYNC=1 run_shape sync 3
units=$(grep -c 'unit [0-9]' "$work/sync-stub.log")
if [ "$units" -eq 0 ]; then
    echo "FAIL a) no access unit reached the daemon: the driver held the pictures back"
    fail=1
else
    echo "PASS a) the daemon was given $units access units"
fi
if [ "$shape_rc" = 124 ]; then
    echo "FAIL b) the client never came back from vaSyncSurface (it had to be killed): a decoder that produces nothing must fail"
    fail=1
elif grep -q "vaSyncSurface -> [1-9]" "$work/sync-probe.log"; then
    echo "PASS b) a picture that never arrived failed the sync instead of waiting forever"
elif grep -q "vaSyncSurface -> 0" "$work/sync-probe.log"; then
    echo "NOTE b) every frame was ready at once (a live daemon?); no wait was exercised"
else
    echo "FAIL b) the probe did not report vaSyncSurface at all"
    fail=1
fi

# c) the streaming shape is unchanged
SYNC=0 run_shape plain 4
punits=$(grep -c 'unit [0-9]' "$work/plain-stub.log")
if ! grep -q "done: 4 frames" "$work/plain-probe.log"; then
    echo "FAIL c) plain decoding did not produce 4 frames: $(grep -E 'frame [0-9]|receive_frame' "$work/plain-probe.log" | tail -1)"
    fail=1
elif [ "$punits" -lt 2 ]; then
    echo "FAIL c) plain decoding submitted $punits access units to the daemon"
    fail=1
else
    echo "PASS c) plain decoding: 4 frames, $punits units submitted"
fi

echo "va-client-check: $([ $fail = 0 ] && echo PASS || echo FAIL)"
exit $fail
