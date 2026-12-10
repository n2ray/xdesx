#!/bin/sh
# What a client that waits for every picture gets: the bridge's own throughput.
#
#   sh fps.sh DRIVER_DIR CLIP [CLIP...]
#
# DRIVER_DIR is a tarball unpacked in the xdesk-gpu layout
# (DIR/usr/lib/aarch64-linux-gnu).  The daemon is va-stub-frames.py, which
# answers every access unit with a frame at once, so the decoder is never the
# bottleneck and the rate measured is the bridge's: a bridge that holds a
# picture until the next descriptor answers one picture per drain interval.
#
# The client is va-decode-probe with DEC_SYNC and DEC_EXPORT - a sync and an
# export of every picture before it sends the next packet, which is what Firefox
# does with a VA surface and what mpv's hwdec=vaapi does with a map.  Against
# the real daemon the same client is the owner's run (see the README); this
# fixture is the part measurable over SSH.
#
# Prints PASS/FAIL per clip and exits non-zero when a clip is slower than its
# own stream rate.
set -u
drv=${1:?driver dir}; shift
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
probe=$here/va-decode-probe
[ -x "$probe" ] || { echo "FAIL no $probe (build it, see va-decode-probe.c)"; exit 1; }
[ -d "$drv/usr/lib/aarch64-linux-gnu" ] || { echo "FAIL no driver in $drv"; exit 1; }
rc=0

for clip in "$@"; do
    tag=$(basename "$clip" .mp4)
    out=$here/fps-out/$tag
    mkdir -p "$out"
    sock=/tmp/fps-$tag.sock
    rm -f "$sock"
    python3 "$here/va-stub-frames.py" "$sock" >"$out/stub.log" 2>&1 &
    stub=$!
    sleep 1
    lib=$drv/usr/lib/aarch64-linux-gnu
    LD_LIBRARY_PATH=$lib LIBVA_DRIVERS_PATH=$lib/dri TERMUX_VA_SOCKET=$sock \
        DEC_SYNC=1 DEC_EXPORT=1 \
        timeout 300 "$probe" "$clip" 600 >"$out/probe.log" 2>&1
    kill $stub 2>/dev/null
    wait $stub 2>/dev/null
    line=$(grep "done:" "$out/probe.log" | tail -1)
    case $line in
    *PASS*) echo "PASS $tag: ${line#*: }" ;;
    *SLOW*) echo "FAIL $tag: ${line#*: }"; rc=1 ;;
    *)      # No summary line: the run hit the timeout, which is what a bridge
            # that withholds pictures looks like (one picture per drain
            # interval).  Report how far it got and when.
            frames=$(grep -cE "^ +[0-9.]+ ms: frame " "$out/probe.log")
            last=$(grep -E "^ +[0-9.]+ ms: frame " "$out/probe.log" |
                   tail -1 | awk '{print $1}')
            echo "FAIL $tag: $frames frame(s) in ${last:-0} ms, timed out" \
                 "(log $out/probe.log)"
            rc=1 ;;
    esac
done
exit $rc
