#!/bin/bash
# Round 137 - capture the Townscaper device loss with GFXReconstruct, and replay it without the game.
#
# Townscaper (Unity, 32-bit D3D11) under DroidDeck-Proton 11-14.2 (Wine wow64 + FEX) on the phone's
# vendor driver loses the Vulkan device ~8.5 s after the queue starts, in every run, at graphics
# timeline ~1200-1222; DXVK 2.6.2 never does (rounds 132/133). Every instrument so far watched the
# API from outside. This round records the run itself - every Vulkan call and the memory it touches -
# with the GFXReconstruct capture layer, and replays the recording on the same driver without Wine,
# Unity or Steam. If the replay loses the device, the search for the killer draw no longer needs the
# game, an owner, or ten seconds of boot.
#
# The layer chain, app first (the loader inserts VK_INSTANCE_LAYERS in the order given):
#
#     DXVK -> VK_LAYER_LUNARG_gfxreconstruct -> VK_LAYER_XDESX_wine_placed -> wsi (implicit) -> driver
#
# so the capture holds the calls DXVK made, not wine_placed's own bookkeeping, and wine_placed stays
# in the chain exactly where the game had it. ~/.local/bin/xdesx-wine-vulkan prepends wine_placed to
# VK_INSTANCE_LAYERS; it leaves the order alone when the name is already there, which is why the step
# passes both names with the capture layer first (the same trick round 130 used for validation).
#
# Steps (one Steam restart each, because Steam hands its environment to the game):
#
#   cap311   Proton's own DXVK 3.1.1 (the game's two DLLs moved aside), capturing the whole run to
#            $root/capture/cap311.gfxr - the run that loses the device
#   cap262   the game's own DXVK 2.6.2, same capture - the control that must stay ALIVE
#
#   ll       what the game directory holds now, and the staged GFXReconstruct build with hashes
#   facts    session, driver, staged tools, layer manifest, screen, the game directory as found
#   info [f] gfxrecon-info on a capture (default: both of this round's), file sizes, frames
#   tiny     capture and replay a tiny Vulkan program (the probe of round 133) - no game, no owner
#   replay311 [f]      replay the 3.1.1 capture without a window (--swapchain offscreen, --sync)
#   replay311_win [f]  the same replay with a real X11 window (needs DISPLAY, i.e. the desktop's own
#                      terminal); faithful where offscreen is not
#   replay262 [f]      the 2.6.2 capture, same command - the control replay
#   quit_at <n> [f]    replay 3.1.1 and stop after frame n (the bisect step: --quit-after-frame, which
#                      takes a value in this tag but is missing from --help)
#   dump_range <a-b> [f] gfxrecon-convert of the 3.1.1 capture for frames a-b (convert's numbering is
#                      zero-indexed and inclusive): the draw/dispatch calls of that window, counted and
#                      listed with their API-call index
#   all      cap311, then cap262, then info on both (~8 min: 180 s and 90 s of game)
#
# The verdict of a capture step is LOST/ALIVE as the library classifies it, with two additions: a step
# whose GFXReconstruct log file is missing did not load the layer in the game's process and is
# NOTREACHED; a step with no capture file, or one gfxrecon-info cannot read, is NOCAPTURE.
#
# The game's own two DLLs are moved to $root/orig and put back by the trap (EXIT INT TERM HUP).
# Nothing outside ~/cbt/r137 is written, except the two DLLs in the game directory, Steam, its log,
# and Proton's user_settings.py (written for VK_LOADER_DEBUG and removed by the trap).
set -u

# The script's own directory, not $HOME: the desktop terminal that runs this runs as fake root with
# HOME=/root, and everything this round needs lives beside the script.
here=$(cd -- "$(dirname -- "$0")" && pwd)
cbt=$(dirname -- "$here")
root_dir=${ROOT:-$here}
export ROOT=$root_dir
export GAME_WAIT=${GAME_WAIT:-180}
export PAINT_C=${PAINT_C:-$cbt/r126/paint.c}
export DESK_LIB=${DESK_LIB:-$cbt/r126/desk-lib.sh}

usage() {
    echo "usage: $0 [ll|facts|cap311|cap262|all|info [file]|tiny|replay311 [file]|replay311_win [file]|replay262 [file]|quit_at <frame> [file]|dump_range <a-b> [file]]" >&2
    exit 2
}

# shellcheck disable=SC1090
. "$DESK_LIB"

gfxr=$root/gfxr
gf_layer=$gfxr/layer
gf_bin=$gfxr/bin
gf_layer_name=VK_LAYER_LUNARG_gfxreconstruct
placed_layer_name=VK_LAYER_XDESX_wine_placed
cap=$root/capture
# The probe of round 133: a windowless Vulkan client that uses the placed map the way Wine does.
probe=${PROBE:-$cbt/r133/probe/placed-memory-probe}
# Extra environment for the capture steps, e.g. GFXRECON_PAGE_GUARD_ALIGN_BUFFER_SIZES=0 (which stops
# the layer from rounding buffer sizes and alignments up to the page size - closer to the game's own
# numbers, but then a CPU write that shares a page with GPU-written data can be lost in the capture).
cap_extra=${CAP_EXTRA:-}
proton_dir="$steam_dir/compatibilitytools.d/DroidDeck-Proton 11-14.2"
us_file=$proton_dir/user_settings.py
us_made=0

# The game is 1280x800 with the title screen at 1504x720-odd once the borders are off; "ish" is a
# tolerance of 32 px, and both numbers are printed so a surprising size is visible rather than implied.
swap_close() {
    awk -v s="$1" 'BEGIN {
        split(s, a, "x");
        if (a[1] + 0 > 1472 && a[1] + 0 < 1536 && a[2] + 0 > 688 && a[2] + 0 < 752) exit 0;
        exit 1
    }'
}

step_created_device() {
    ! grep -aq 'Failed to create Vulkan device' "$out/$1.proton.log" 2>/dev/null
}

# The library's verdict, then the facts ALIVE has to be earned with (round 132's rule, kept: a title
# screen that DXVK never presented is not a measurement).
classify_step_lib=$(declare -f classify_step | sed '1s/classify_step/classify_step_lib/')
eval "$classify_step_lib"
classify_step() {
    classify_step_lib "$@"

    local log=$out/$step.proton.log swap=''

    [ "$SVERDICT" = ALIVE ] || return 0

    swap=$(grep -ao 'Buffer size: *[0-9]*x[0-9]*' "$log" 2>/dev/null | sed 's/.*: *//' | head -1)
    if ! step_created_device "$step"; then
        SVERDICT=INCONCLUSIVE
        VERDICT="NOT ALIVE - no device loss, but DXVK says 'Failed to create Vulkan device' (${swap:-no} swapchain): nothing rendered, so nothing was measured"
    elif [ -z "$swap" ] || ! swap_close "$swap"; then
        SVERDICT=INCONCLUSIVE
        VERDICT="NOT ALIVE - no device loss, but the swapchain is ${swap:-absent}, not the game's 1504x720-odd one: no picture, so nothing was measured"
    fi
}

# --- Proton's user_settings.py: the only way loader debug reaches the game's process -----------------
# Proton imports this file inside the container just before wine starts. It is written for one run and
# removed by the trap; an existing file is never touched (the step then runs without loader debug).
us_write() {
    [ -e "$us_file" ] && { log "    $us_file exists (not ours) - no VK_LOADER_DEBUG this run"; return 0; }
    mkdir -p "$proton_dir" 2>/dev/null
    cat >"$us_file" <<'PY' || { log "    STOP: cannot write $us_file"; return 1; }
# written by ~/cbt/r137/desk.sh, removed at its end
user_settings = {
    "VK_LOADER_DEBUG": "error,layer",
}
PY
    us_made=1
    rm -f "$proton_dir"/__pycache__/user_settings*.pyc
    log "    loader debug via Proton's user_settings.py (removed at the end)"
}

cleanup137() {
    local rc=$?
    [ "$ran_game" = 1 ] && stop_game
    if [ "$took" = 1 ]; then
        if restore_orig; then printf 'the game directory holds its own DLLs again\n' >>"$out/trap.txt"
        else printf 'STOP: could not put the original DLLs back, they are in %s/orig\n' "$root" >>"$out/trap.txt"; fi
    fi
    if [ "$us_made" = 1 ]; then rm -f "$us_file" "$proton_dir"/__pycache__/user_settings*.pyc; fi
    return $rc
}
trap cleanup137 EXIT INT TERM HUP

# --- GFXReconstruct on the guest ----------------------------------------------------------------
gf_present() {
    local f
    for f in "$gf_layer/libVkLayer_gfxreconstruct.so" "$gf_layer/VkLayer_gfxreconstruct.json" \
             "$gf_bin/gfxrecon-replay" "$gf_bin/gfxrecon-info"; do
        [ -f "$f" ] || { log "STOP: no $f - copy the build from the VM (linux/vendor-wsi/gfxr/build.sh)"; return 1; }
    done
    return 0
}

gf_version() {
    "$gf_bin/gfxrecon-replay" --version 2>/dev/null | sed -n 's/^  GFXReconstruct Version *//p' | head -1
}

# gfxrecon-info's own summary, and the numbers the verdict needs: does the file parse, how many
# frames did it record, how big is it. (gfxrecon-info prints a summary only - no call list - so the
# call count comes from gfxrecon-convert when a window is dumped, see dump_range.)
gf_info() {
    local f=$1 tag=$2 frames size alloc pipes tgt size_ok
    size=$(stat -c %s "$f" 2>/dev/null || echo 0)
    "$gf_bin/gfxrecon-info" "$f" >"$out/$tag.info.txt" 2>&1
    size_ok=$?
    frames=$(sed -n 's/^[[:space:]]*Total frames: *//p' "$out/$tag.info.txt" | head -1)
    alloc=$(sed -n 's/^[[:space:]]*Total allocations: *//p' "$out/$tag.info.txt" | head -1)
    pipes=$(sed -n 's/^[[:space:]]*Total \(graphics\|compute\) pipelines: *//p' "$out/$tag.info.txt" | paste -sd/ -)
    tgt=$(sed -n 's/^[[:space:]]*Target API version: *//p' "$out/$tag.info.txt" | head -1)
    {
        echo "  file          $f"
        echo "  size          $size bytes ($(awk -v b="$size" 'BEGIN{printf "%.1f MiB", b/1048576}'))"
        echo "  gfxrecon-info exit $size_ok, frames ${frames:-<no line>}, allocations ${alloc:-<none>}, pipelines ${pipes:-<none>}"
        echo "  exe           $(sed -n 's/^[[:space:]]*Application exe name: *//p' "$out/$tag.info.txt" | head -1)"
        echo "  compression   $(sed -n 's/^[[:space:]]*Compression format: *//p' "$out/$tag.info.txt" | head -1)"
        echo "  device        $(sed -n 's/^[[:space:]]*Device name: *//p' "$out/$tag.info.txt" | head -1), target API ${tgt:-?}"
    } | tee -a "$summary"
    FRAMES=${frames:-0}
    SIZE=$size
    return $size_ok
}

# What the capture step did: did the layer load in the game's process, did the file survive the loss,
# and what does DXVK's own log say about the device.
capture_report() {
    local st=$1 log=$out/$1.capture.log f=$cap/$1.gfxr
    local n=0 first='' lost=0

    if [ ! -f "$log" ]; then
        SVERDICT=NOTREACHED
        VERDICT="NOT REACHED - GFXReconstruct wrote no log at $log, so the capture layer never loaded in the game's process; this step recorded nothing"
        result "$st" "$VERDICT"
        return 0
    fi
    n=$(grep -ac . "$log" 2>/dev/null || true)
    : "${n:=0}"
    lost=$(grep -ac 'VK_ERROR_DEVICE_LOST' "$out/$st.proton.log" 2>/dev/null || true)
    : "${lost:=0}"

    {
        echo "=== $st: the capture"
        echo "  layer log     $log ($n lines)"
        echo "  capture       $f"
        echo "  loader        $(grep -ac 'Insert instance layer' "$out/$st.proton.log" 2>/dev/null || echo 0) 'Insert instance layer' line(s) in the Proton log"
    } | tee -a "$summary"
    grep -a -m2 'VK_LAYER_LUNARG_gfxreconstruct' "$out/$st.proton.log" 2>/dev/null | cut -c1-200 | sed 's/^/      /' | tee -a "$summary"
    head -3 "$log" | cut -c1-200 | sed 's/^/      /' | tee -a "$summary"

    if [ ! -s "$f" ]; then
        result "$st" "NOCAPTURE - the layer loaded but wrote no capture file at $f (DXVK loss ${lost}x)"
        return 0
    fi
    gf_info "$f" "$st"
    result "$st" "CAPTURED - $(awk -v b="$SIZE" 'BEGIN{printf "%.1f MiB", b/1048576}'), ${FRAMES:-0} frame(s), DXVK loss ${lost}x; layer log $log"
}

# --- the capture steps --------------------------------------------------------------------------
# The environment every capture step needs. Kept in one function so both steps are provably the same
# except for DXVK: the layer order, the file, and the flush-after-every-packet that makes a file
# written by a process that is about to lose its device still complete up to the loss.
cap_env() {
    local st=$1
    printf '%s\n' \
        "VK_LAYER_PATH=$gf_layer" \
        "VK_INSTANCE_LAYERS=$gf_layer_name:$placed_layer_name" \
        "GFXRECON_CAPTURE_FILE=$cap/$st.gfxr" \
        "GFXRECON_CAPTURE_FILE_TIMESTAMP=0" \
        "GFXRECON_CAPTURE_FILE_FLUSH=1" \
        "GFXRECON_LOG_LEVEL=info" \
        "GFXRECON_LOG_FILE=$out/$st.capture.log" \
        "GFXRECON_LOG_FILE_FLUSH_AFTER_WRITE=1"
}

cap_run() {
    local st=$1 what=$2
    local -a envs=()
    local line
    rm -f "$cap/$st.gfxr" "$out/$st.capture.log"
    while IFS= read -r line; do envs+=("$line"); done < <(cap_env "$st")
    [ -n "$cap_extra" ] && envs+=("$cap_extra")
    us_write
    run_step "$st" "$what" "${envs[@]}"
    capture_report "$st"
}

cap311() {
    take_orig || { result cap311 "STOP - the game directory is not in the state this run expects"; return 0; }
    # The game's two DLLs are aside, so Proton's own DXVK 3.1.1 is the one that loads.
    WANT_VERSION=3.1.1
    cap_run cap311 "Proton's own DXVK 3.1.1, capture layer above wine_placed, whole run captured"
}

cap262() {
    restore_orig || { result cap262 "STOP - the game's own DLLs are not in $root/orig"; return 0; }
    log "    the game's own DXVK is back in place"
    WANT_VERSION=2.6.2
    # The control is not the run this round is about, so its wait is shorter (the library reads
    # game_wait, not GAME_WAIT, at run time).
    game_wait=${GAME_WAIT_262:-90}
    cap_run cap262 "the game's own DXVK 2.6.2, same capture (the control)"
    game_wait=${GAME_WAIT:-180}
}

# --- replay ------------------------------------------------------------------------------------
# Replay runs the recorded calls on the same vendor driver, with wine_placed in the chain, because the
# capture contains VK_EXT_map_memory_placed: DXVK (through Wine) maps memory at addresses of its own
# choosing (e.g. 0x10000000) and only wine_placed can honour that on this driver - the vendor ICD
# offers VK_KHR_map_memory2 but not VK_EXT_map_memory_placed. Upstream gfxreconstruct cannot replay
# such a capture at all (it decodes the address and then drops it: the replayed vkMapMemory2 arrives
# with pPlacedAddress == NULL and every map fails with VK_ERROR_MEMORY_MAP_FAILED); the build this
# round uses keeps the captured address, which is the one-line change in linux/vendor-wsi/gfxr/build.sh.
replay_env() {
    printf '%s\n' \
        "XDESX_WINE_PLACED=1" \
        "VK_LAYER_PATH=${XDESX_GPU_DIR:?}/placed" \
        "VK_INSTANCE_LAYERS=$placed_layer_name" \
        "XDESX_GPU_DIAGNOSTICS=1"
}

# One replay. $1 tag, $2 capture, the rest are gfxrecon-replay options. Sets RVERDICT/RWHAT.
replay_run() {
    local tag=$1 file=$2
    shift 2
    local -a envs=()
    local line rc loss fatal
    [ -f "$file" ] || { result "$tag" "STOP - no capture at $file"; return 0; }
    gf_present || { result "$tag" "STOP - the replay tools are not staged"; return 0; }
    log "--- $tag: replay $file $*"
    while IFS= read -r line; do envs+=("$line"); done < <(replay_env)
    [ -n "${replay_extra:-}" ] && envs+=("$replay_extra")
    env "${envs[@]}" timeout "${REPLAY_TIMEOUT:-900}" \
        "$gf_bin/gfxrecon-replay" --log-level info "$@" "$file" >"$out/$tag.log" 2>&1
    rc=$?
    loss=$(grep -ac 'VK_ERROR_DEVICE_LOST' "$out/$tag.log" 2>/dev/null || true)
    : "${loss:=0}"
    fatal=$(grep -a -m1 '^\[gfxrecon\] FATAL\|Replay has encountered a fatal error' "$out/$tag.log" 2>/dev/null | cut -c1-200)
    {
        echo "=== $tag: gfxrecon-replay $* $file"
        echo "  exit          $rc"
        echo "  device lost   $loss line(s) of VK_ERROR_DEVICE_LOST"
        echo "  last frame    $(grep -a 'End timer' "$out/$tag.log" | tail -1 | sed 's/.*Frame: *//; s/) .*//')"
        echo "  DD_PLACED     $(grep -ac 'DD_PLACED map size' "$out/$tag.log" 2>/dev/null || echo 0) placed map(s), $(grep -ac 'DD_PLACED device active' "$out/$tag.log" 2>/dev/null || echo 0) device(s)"
        [ -n "$fatal" ] && echo "  fatal         $fatal"
    } | tee -a "$summary"
    case $rc in
        0)  if [ "$loss" -gt 0 ]; then
                result "$tag" "REPRODUCED - the replay ended cleanly but VK_ERROR_DEVICE_LOST is in its log (${loss}x); same loss, no game"
            else
                result "$tag" "SURVIVED - the replay ran to the end of the capture and the device stayed up"
            fi ;;
        *)  if [ "$loss" -gt 0 ]; then
                result "$tag" "REPRODUCED - the device was lost in the replay (exit $rc, ${loss} line(s)); same loss, no game"
            else
                result "$tag" "BROKEN - the replay failed before the device was lost (exit $rc): ${fatal:-see $out/$tag.log}"
            fi ;;
    esac
}

cap_path() {
    local f=${1:-}
    [ -n "$f" ] || f=$cap/cap311.gfxr
    echo "$f"
}

replay_offscreen() {
    # No window at all: gfxreconstruct makes the surface and swapchain handles fake and drops presents,
    # while the draws, dispatches and copies run unchanged on the GPU. --sync waits for each queue at
    # every frame boundary, so the frame the device dies in is the last one the log names.
    #
    # DISABLE_WSI_LAYER=1: the capture was taken BELOW the implicit wsi layer (the loader puts implicit
    # layers above explicit ones - measured, see the result), so its calls are already the ones the wsi
    # layer made. Replaying them through the wsi layer again would apply its surface/swapchain handling
    # twice. The vendor ICD offers VK_KHR_xlib_surface/xcb_surface itself, so nothing is lost.
    replay_extra=DISABLE_WSI_LAYER=1
    replay_run "$1" "$2" --swapchain offscreen --sync
    replay_extra=
}

replay_windowed() {
    need_display "$1" || return 0
    # A real X11 window on the game's own surface path, which the offscreen replay does not exercise.
    # The wsi layer stays on here (its AHB swapchain is the only path that presents on this guest) -
    # so this variant is faithful to the presented picture but does apply the layer twice; read its
    # log for 'xdesx-ahb: imported swapchain pixmap' before believing a difference. -m remap is left
    # out: the captured addresses are the placed ones wine_placed is asked to honour.
    replay_run "$1" "$2" --sync
}

# --- info, tiny, convert ----------------------------------------------------------------------
info_mode() {
    local f=${1:-}
    gf_present || { result info "STOP - the replay tools are not staged"; return 0; }
    if [ -n "$f" ]; then
        gf_info "$f" "info-$(basename -- "$f")"
        result info "$(basename -- "$f"): ${FRAMES:-0} frame(s), $SIZE bytes"
        return 0
    fi
    local s
    for s in cap311 cap262; do
        if [ -s "$cap/$s.gfxr" ]; then gf_info "$cap/$s.gfxr" "$s"; else log "    no capture at $cap/$s.gfxr"; fi
    done
    result info "$(ls -l "$cap"/*.gfxr 2>/dev/null | wc -l) capture file(s) in $cap (see summary above and $out/*.info.txt)"
}

# The tiny capture: the round 133 probe, whose placed map is the same call shape Wine makes, recorded
# and replayed end to end. This is the test that needs no game and no owner - if it fails, nothing
# downstream is worth running.
tiny_mode() {
    local d=$root/tiny
    mkdir -p "$d" || { result tiny "STOP - cannot create $d"; return 0; }
    gf_present || { result tiny "STOP - the replay tools are not staged"; return 0; }
    [ -x "$probe" ] || { result tiny "STOP - no probe at $probe"; return 0; }
    rm -f "$d/tiny.gfxr" "$d/capture.log" "$d/replay.log"
    log "--- tiny: capture $probe"
    env XDESX_WINE_PLACED=1 XDESX_GPU_DIAGNOSTICS=1 \
        VK_LAYER_PATH="$XDESX_GPU_DIR/placed:$gf_layer" \
        VK_INSTANCE_LAYERS="$gf_layer_name:$placed_layer_name" \
        GFXRECON_CAPTURE_FILE="$d/tiny.gfxr" GFXRECON_CAPTURE_FILE_TIMESTAMP=0 \
        GFXRECON_CAPTURE_FILE_FLUSH=1 GFXRECON_LOG_LEVEL=info \
        timeout 300 "$probe" --size 4194304 >"$d/capture.log" 2>&1
    local rc=$? pass step_fail
    pass=$(grep -ac '^ STEP .* PASS' "$d/capture.log" 2>/dev/null || true)
    step_fail=$(grep -ac '^\(FAIL\| STEP .* FAIL\)' "$d/capture.log" 2>/dev/null || true)
    : "${pass:=0}"; : "${step_fail:=0}"
    echo "  probe         exit $rc, $pass PASS step(s), $step_fail FAIL step(s)" | tee -a "$summary"
    [ "$rc" = 0 ] && [ "$pass" -ge 9 ] || { result tiny "FAIL - the probe under the capture layer: exit $rc, $pass PASS (see $d/capture.log)"; return 0; }
    gf_info "$d/tiny.gfxr" tiny
    replay_run tiny-replay "$d/tiny.gfxr"
    result tiny "capture and replay of the probe: $pass PASS steps, $(awk -v b="$SIZE" 'BEGIN{printf "%.0f KiB", b/1024}') capture, see $d/ and $out/tiny*.log"
}

# gfxrecon-convert of a frame window: the draw and dispatch calls are what can kill a GPU, so they are
# counted and the last ones are printed with the pipeline each binds.
dump_range() {
    local range=$1 f
    f=$(cap_path "${2:-}")
    [ -f "$f" ] || { result dump "STOP - no capture at $f"; return 0; }
    gf_present || { result dump "STOP - the replay tools are not staged"; return 0; }
    log "--- dump_range $range: $f"
    "$gf_bin/gfxrecon-convert" --frame-range "$range" --output "$out/convert-${range//[^0-9a-z]/_}.json" "$f" \
        >"$out/convert.log" 2>&1
    local rc=$? json=$out/convert-${range//[^0-9a-z]/_}.json
    {
        echo "=== gfxrecon-convert --frame-range $range (exit $rc)"
        echo "  file          $json ($(stat -c %s "$json" 2>/dev/null || echo 0) bytes)"
        echo "  vkCmdDraw*    $(grep -ac '"name": "vkCmdDraw' "$json" 2>/dev/null || echo 0)"
        echo "  vkCmdDispatch $(grep -ac '"name": "vkCmdDispatch' "$json" 2>/dev/null || echo 0)"
        echo "  the last draw/dispatch calls, with their API-call index"
        awk '/"index": *[0-9]+/ { idx = $0; gsub(/[^0-9]/, "", idx) }
             /"name": "vkCmd(Draw|Dispatch)/ { n = $0; sub(/^ *"name": *"/, "", n); sub(/".*/, "", n);
                                                printf "    %8s  %s\n", idx, n }' "$json" 2>/dev/null | tail -20
    } | tee -a "$summary"
    result dump "$range into $json (exit $rc)"
}

ll_mode() { ll; }

facts_gfxr() {
    {
        echo
        echo "=== round 137: GFXReconstruct"
        echo "  tools         $gf_bin ($(gf_version))"
        echo "  layer         $gf_layer/libVkLayer_gfxreconstruct.so ($(sha256 "$gf_layer/libVkLayer_gfxreconstruct.so" 2>/dev/null | cut -c1-16)), manifest present: $([ -f "$gf_layer/VkLayer_gfxreconstruct.json" ] && echo yes || echo no)"
        echo "  placed        ${XDESX_GPU_DIR:-<no vendor session>}/placed/libxdesx-wine-placed.so ($(sha256 "${XDESX_GPU_DIR:-/nonexistent}/placed/libxdesx-wine-placed.so" 2>/dev/null | cut -c1-16))"
        echo "  probe         $probe"
        echo "  captures      $(ls -l "$cap"/*.gfxr 2>/dev/null | awk '{printf "%s (%s bytes) ", $9, $5}')"
        echo "  capture extra ${cap_extra:-<none>}"
    } | tee -a "$summary"
}

mkdir -p "$out" "$cap" || exit 1
: >"$summary"

vendor_session || { echo "not a vendor session - switch to the Qualcomm driver first" >&2; exit 1; }

case "${1:-all}" in
    ll)     ll_mode; facts_gfxr ;;
    facts)  facts; facts_gfxr ;;
    cap311) need_display cap311 && build_paint && cap311 ;;
    cap262) need_display cap262 && build_paint && cap262 ;;
    all)
        need_display all && build_paint || exit 1
        facts
        facts_gfxr
        cap311
        cap262
        info_mode
        ;;
    info)   info_mode "${2:-}" ;;
    tiny)   tiny_mode ;;
    replay311)     replay_offscreen replay311 "$(cap_path "${2:-}")" ;;
    replay311_win) replay_windowed  replay311_win "$(cap_path "${2:-}")" ;;
    replay262)     replay_offscreen replay262 "$(cap_path "${2:-$cap/cap262.gfxr}")" ;;
    quit_at)
        [ -n "${2:-}" ] || usage
        replay_run "quit-$2" "$(cap_path "${3:-}")" --swapchain offscreen --sync --quit-after-frame "$2"
        ;;
    dump_range)
        [ -n "${2:-}" ] || usage
        dump_range "$2" "${3:-}"
        ;;
    *) usage ;;
esac
log "done: $summary"
echo done
