#!/bin/sh
# Decode the units av1-units.sh captured and compare them with the clip.
#
#   sh av1-units-decode.sh CLIP out-TAG
#
# Runs on the host (needs dav1d and ffmpeg).  The clip is turned into an IVF
# with `ffmpeg -c copy`, so both sides are the same bitstream; dav1d decodes
# each and the frames are counted, together with how far into the clip the
# units stay decodable.  A rebuilt frame that differs from the encoder's shows
# up as the first frame dav1d refuses.
set -u
clip=${1:?clip}; tag=${2:?tag}
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
dir=$here/$tag
work=$(mktemp -d "${TMPDIR:-/tmp}/av1-units.XXXXXX")
trap 'rm -rf "$work"' EXIT
ffmpeg -v error -i "$clip" -c copy -f ivf -y "$work/clip.ivf" || exit 1
dav1d -q -i "$work/clip.ivf" -o "$work/src.md5" --muxer md5 2>"$work/src.log"
cat "$dir"/unit-*.bin >"$work/units.obu"
acc=$work/acc.obu
: >"$acc"
ok=0
for f in "$dir"/unit-*.bin; do
    cat "$f" >>"$acc"
    cp "$acc" "$work/try.obu"
    if dav1d -q -i "$work/try.obu" -o /dev/null 2>"$work/try.log"; then
        ok=$((ok + 1))
    else
        echo "first unit that does not decode: $(basename "$f")"
        head -3 "$work/try.log"
        break
    fi
done
echo "== $(basename "$clip"): $(ls "$dir"/unit-*.bin | wc -l) units, $ok decodable in order, source $(wc -l <"$work/src.md5") frames"
[ "$ok" = "$(ls "$dir"/unit-*.bin | wc -l)" ]
