#!/bin/bash
# What Turnip's TU_DEBUG=sysmem costs, measured: the A/B the 1.0 audit asked for (round 113, section 5 item 8).
#
# The session's default is sysmem for every Vulkan program (lorie-app/src/main/assets/linux/xdesx-session), because
# Turnip's tiled rendering flickers where SurfaceFlinger composes the screen on the GPU (COMPATIBILITY.md: SolidCraft;
# MANUAL.md: the car's display) - which is every program, not just the one that showed it. The cost of that choice was
# never measured, only assumed. This measures the other side of the trade: the same program, tiling on and off.
#
# glbench2 (tools/webgl-bench/probes/glbench2.c) is the probe, and it needs nothing but the GPU: no window, no browser,
# no display - so this runs in the desktop's terminal and over SSH alike.
#   fill   one quad over the whole buffer with an 8-iteration complex-multiply shader: the fill rate
#   draws  2000 draw calls of 10 instanced quads each: the per-call submission cost
# The two runs alternate, so a clock that drifts during the measurement moves both sides alike.
#
#   bash linux/hwvideo/turnip-sysmem.sh                # 5 runs each way at 2560x1600
#   bash linux/hwvideo/turnip-sysmem.sh 1280 800 9     # another size, another number of runs (odd, for the median)
#
# Needs a built probe: XDESX_GLBENCH names one, otherwise the one the webglperf round builds is used. To build it:
#   gcc -O2 -Iinc glbench2.c -o glbench2 -l:libEGL.so.1 -l:libGLESv2.so.2 -lm      (inc/: the Khronos headers)
set -u

width=${1:-2560}
height=${2:-1600}
runs=${3:-5}
icd=${XDESX_TURNIP_ICD:-/usr/share/vulkan/icd.d/freedreno_icd.json}
bench=${XDESX_GLBENCH:-$HOME/cbt/r109/glbench2}
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-turnip-sysmem.XXXXXX")
trap 'rm -rf "$work"' EXIT

if [ ! -x "$bench" ]; then
    echo "no built probe at $bench (XDESX_GLBENCH names one; the build line is in this script's header)" >&2
    exit 2
fi
if [ ! -r "$icd" ]; then
    echo "no Turnip ICD at $icd (XDESX_TURNIP_ICD names one)" >&2
    exit 2
fi

# One run of one setting: the renderer string (what was actually measured) and the two numbers.
run() {
    local tu=$1 out
    if [ "$tu" = sysmem ]; then
        out=$(env TU_DEBUG=sysmem EGL_PLATFORM=surfaceless VK_DRIVER_FILES="$icd" "$bench" "$width" "$height" 2>/dev/null)
    else
        out=$(env -u TU_DEBUG EGL_PLATFORM=surfaceless VK_DRIVER_FILES="$icd" "$bench" "$width" "$height" 2>/dev/null)
    fi
    printf '%s\n' "$out" | sed -n 's/^renderer=//p' | head -1 >>"$work/renderer-$tu.txt"
    printf '%s\n' "$out" | sed -n 's/^fill  1quad.*ms=\([0-9.]*\).*/\1/p' >>"$work/fill-$tu.txt"
    printf '%s\n' "$out" | sed -n 's/^draws_2000.*ms=\([0-9.]*\).*/\1/p' >>"$work/draws-$tu.txt"
}

: >"$work/fill-tiled.txt"; : >"$work/fill-sysmem.txt"
: >"$work/draws-tiled.txt"; : >"$work/draws-sysmem.txt"
for i in $(seq "$runs"); do
    run tiled
    run sysmem
done

median() { sort -n | awk '{ v[NR] = $1 } END { if (NR) printf "%.2f", v[int((NR + 1) / 2)] }'; }
mean()   { awk '{ s += $1; n++ } END { if (n) printf "%.2f", s / n }'; }
delta()  { awk -v a="$1" -v b="$2" 'BEGIN { if (b > 0) printf "%+.1f%%", 100 * (a - b) / b; else printf "n/a" }'; }

renderer=$(head -1 "$work/renderer-tiled.txt")
echo "Turnip sysmem A/B - ${renderer:-renderer not named}, ${width}x${height}, $runs run(s) each way"
echo
printf '%-22s %10s %10s\n' '' 'fill ms' 'draws ms'
printf '%-22s %10s %10s\n' 'tiled (no TU_DEBUG)' "$(median <"$work/fill-tiled.txt")" "$(median <"$work/draws-tiled.txt")"
printf '%-22s %10s %10s\n' 'sysmem (the session)' "$(median <"$work/fill-sysmem.txt")" "$(median <"$work/draws-sysmem.txt")"
printf '%-22s %10s %10s\n' 'sysmem vs tiled' \
    "$(delta "$(median <"$work/fill-sysmem.txt")" "$(median <"$work/fill-tiled.txt")")" \
    "$(delta "$(median <"$work/draws-sysmem.txt")" "$(median <"$work/draws-tiled.txt")")"
echo
printf '%-22s %10s %10s\n' '' 'fill mean' 'draws mean'
printf '%-22s %10s %10s\n' 'tiled' "$(mean <"$work/fill-tiled.txt")" "$(mean <"$work/draws-tiled.txt")"
printf '%-22s %10s %10s\n' 'sysmem' "$(mean <"$work/fill-sysmem.txt")" "$(mean <"$work/draws-sysmem.txt")"
echo
echo "RESULT fill-ms sysmem $(median <"$work/fill-sysmem.txt") tiled $(median <"$work/fill-tiled.txt") $width x $height"
echo "RESULT draws-ms sysmem $(median <"$work/draws-sysmem.txt") tiled $(median <"$work/draws-tiled.txt") $width x $height"
echo "RESULT renderer ${renderer:-not named}"
