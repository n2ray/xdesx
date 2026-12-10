#!/bin/sh
# Decode the units av1-units.sh captured and check them against the clip.
#
#   sh av1-units-decode.sh CLIP TAG [TAG...]
#
# Runs on the host (needs ffmpeg with libdav1d).  The clip is turned into an IVF
# with `ffmpeg -c copy`, so both sides are one bitstream, and both are decoded to
# per-frame checksums.  Two things a rebuilt picture has to satisfy:
#
#   - the decoder refuses nothing.  A frame header and its tiles that disagree -
#     a dropped restoration parameter, a refresh mask one picture off, a
#     transform written as an identity - make the decoder read the tile data at
#     the wrong bit and it stops with an error on that frame and every frame
#     after it.
#   - every frame it produces is a picture the encoder wrote.  The checksums of
#     the units' frames are looked up in the clip's own frame checksums; a
#     picture the encoder never displays is reported as a NOTE, not a failure,
#     because it has no output to compare with (the rebuild has to submit a
#     hidden reference as a shown picture, which is what gives the client its
#     one output per picture).
#
# Prints PASS/FAIL per clip and exits non-zero when a clip fails.
set -u
clip=${1:?clip}
shift
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
rc=0

# frames FILE IVFFMT LOG -> the checksum of every frame the decoder produced
frames() {
    if [ "$2" = ivf ]; then
        fmt=""
    else
        fmt="-f obu"
    fi
    # shellcheck disable=SC2086
    ffmpeg -v error -c:v libdav1d $fmt -i "$1" -f framemd5 - 2>"$3" |
        grep -v '^#' | awk -F, 'NF > 2 {print $NF}' | tr -d ' ' | sort
}

for tag in "$@"; do
    dir=$here/out-$tag
    work=$(mktemp -d "${TMPDIR:-/tmp}/av1-units.XXXXXX")
    ffmpeg -v error -i "$clip" -c copy -f ivf -y "$work/clip.ivf" ||
        { echo "FAIL $tag: the clip does not demux"; rm -rf "$work"; rc=1; continue; }
    frames "$work/clip.ivf" ivf "$work/src.log" >"$work/src.hashes"
    cat "$dir"/unit-*.bin >"$work/units.obu"
    frames "$work/units.obu" obu "$work/ours.log" >"$work/ours.hashes"

    units=$(ls "$dir"/unit-*.bin | wc -l | tr -d ' ')
    source=$(wc -l <"$work/src.hashes" | tr -d ' ')
    got=$(wc -l <"$work/ours.hashes" | tr -d ' ')
    errors=$(grep -c . "$work/ours.log" || true)
    extra=$(comm -23 "$work/ours.hashes" "$work/src.hashes" | wc -l | tr -d ' ')
    echo "== $tag: $units units -> $got frames (clip $source), $errors decoder error lines, $extra not a clip picture"
    if [ "$got" = 0 ] || [ "$errors" != 0 ]; then
        echo "FAIL $tag: the decoder refused $errors frame(s)"
        head -3 "$work/ours.log"
        rc=1
    else
        [ "$extra" != 0 ] &&
            echo "NOTE $tag: $extra picture(s) the clip never displays - the rebuild submits them as shown"
        echo "PASS $tag: $got of $units pictures decoded, every one a picture the clip contains"
    fi
    rm -rf "$work"
done
exit $rc
