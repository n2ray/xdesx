#!/bin/sh
# The units the VA bridge builds for one clip, captured without a decoder.
#
#   sh av1-units.sh CLIP TAG [PICTURES] [DRIVER]
#
# Runs on the phone (or in the desktop's terminal): the client is
# va-decode-probe.c - libavcodec's own VA-API path, the one Firefox and mpv
# take - and the daemon is a stub that answers the handshake and writes every
# access unit the driver submits to out-TAG/unit-NNN.bin.  It never produces a
# frame, so the run measures the *bitstream* the bridge builds, not a decode.
#
#   DRIVER is a tarball unpacked in the xdesx-gpu layout (DIR/usr/lib/...);
#   without it the installed driver is used.
#
# The units are then decoded on the host: av1-units-decode.sh CLIP out-TAG.
set -u
clip=${1:?clip}; tag=${2:?tag}; pictures=${3:-30}; drv=${4:-}
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$here/out-$tag
mkdir -p "$out"
sock=$here/$tag.sock
rm -f "$sock"
python3 "$here/unit-dump.py" "$sock" "$out" 400 >"$out/dump.log" 2>&1 &
stub=$!
sleep 1
if [ -n "$drv" ]; then
    lib=$drv/usr/lib/aarch64-linux-gnu
    LD_LIBRARY_PATH=$lib
    LIBVA_DRIVERS_PATH=$lib/dri
    export LD_LIBRARY_PATH LIBVA_DRIVERS_PATH
fi
TERMUX_VA_SOCKET=$sock LIBVA_DRIVER_NAME=termuxva DMD_VA_LOG=1 \
    timeout 120 "$here/va-decode-probe" "$clip" "$pictures" >"$out/probe.log" 2>&1
rc=$?
kill $stub 2>/dev/null
echo "== $tag: rc=$rc units=$(ls "$out"/unit-*.bin 2>/dev/null | wc -l) log=$out/probe.log"
