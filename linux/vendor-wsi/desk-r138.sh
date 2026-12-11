#!/bin/bash
# Round 138 - capture the Townscaper device loss with GFXReconstruct, with the capture layer where it
# has to be: ABOVE the window-system-integration layer.
#
# Round 137 put the capture layer where the loader puts an explicit layer - below the implicit WSI
# layer - and the capture could not work, by construction: VK_LAYER_window_system_integration takes
# vkCreateSwapchainKHR over for the X11 surfaces it supports
#
#     layer/swapchain_api.cpp:  if (!device_data.should_layer_create_swapchain(surface))
#                                   return device_data.disp.CreateSwapchainKHR(...);
#                               ... *pSwapchain = reinterpret_cast<VkSwapchainKHR>(sc.release());
#
# so it builds its own swapchain, hands the application its own images, and never calls down (nor for
# vkGetSwapchainImagesKHR, vkAcquireNextImageKHR, vkQueuePresentKHR, vkDestroySwapchainKHR - all four
# are answered by the layer when it owns the swapchain). A capture layer below it records no swapchain
# creation at all, while the calls that do reach it carry handles it never saw: the round 137 run
# logged `vulkan_wrappers::GetWrapper() couldn't find Handle: 0x...'s wrapper` once and wrote a
# capture with 0 frames - measured again this round with a stand-in for that layer, see `tiny`.
#
# The fix is ordering, and the loader does allow it: an implicit layer is inserted above the explicit
# ones, and implicit manifests are discovered in search-path order - VK_ADD_IMPLICIT_LAYER_PATH first,
# then the system directories. So the capture layer's own manifest is written as an *implicit* layer
# into $root/implicit and pointed at with VK_ADD_IMPLICIT_LAYER_PATH: the chain becomes
#
#     DXVK -> gfxreconstruct -> wsi (implicit, installed) -> wine_placed -> driver
#
# and the capture holds the application's own swapchain calls (vkCreateSwapchainKHR,
# vkGetSwapchainImagesKHR, vkAcquireNextImageKHR, vkQueuePresentKHR) - which gfxrecon-replay knows how
# to remap - instead of the wsi layer's AHardwareBuffer internals, which cannot be replayed off-device.
#
# The capture layer must NOT also be named in VK_INSTANCE_LAYERS: measured this round, a layer that is
# both an implicit manifest and named there is activated as an explicit layer and lands *below* the
# wsi layer again (the loader's implicit layers go first, and VK_INSTANCE_LAYERS is the explicit
# list). So VK_INSTANCE_LAYERS carries wine_placed only, and every capture step reports the chain the
# loader actually built, marking the step CHAINWRONG if the capture layer ended up below the wsi layer.
#
# The second round 137 problem: a capture killed mid-write was unreadable (`LZ4 decompression failed
# with error -71 ... then bad_alloc`). A compressed block is all-or-nothing; uncompressed packets are
# not. Measured this round: an uncompressed capture cut at 70/90/98 % of its length is read by
# gfxrecon-info with exit 0 and the frames it holds (4/6/7 of 8), and replays. So every capture step
# asks for GFXRECON_CAPTURE_COMPRESSION_TYPE=none, and the control additionally stops at a frame
# boundary (GFXRECON_CAPTURE_FRAMES) where the layer closes the file itself ("Finished recording
# graphics API capture") long before the game is killed.
#
# Steps (one Steam restart each, because Steam hands its environment to the game):
#
#   cap311   Proton's own DXVK 3.1.1 (the game's two DLLs moved aside), capture above the wsi layer
#   cap262   the game's own DXVK 2.6.2, same capture, frames 1-600 then closed - the control
#
#   ll       what the game directory holds now, and the staged GFXReconstruct build with hashes
#   facts    session, driver, staged tools, layer manifest, screen, the game directory as found
#   chain    the loader's layer chain with this round's capture environment, no game, no owner
#   info [f] gfxrecon-info on a capture (default: both of this round's), sizes, frames, exit codes
#   tiny     capture + replay the no-window client twice: below a swapchain-owning layer (0 frames,
#            the round 137 failure) and above it (frames, replay) - no game, no owner
#   tiny_below / tiny_above   one of those two, by name
#   replay311 [f]      replay the 3.1.1 capture without a window (--swapchain offscreen, --sync)
#   replay311_win [f]  the same replay with a real X11 window (needs DISPLAY, i.e. the desktop's own
#                      terminal); REPLAY_WSI=1 keeps the wsi layer in that replay instead of disabling it
#   replay262 [f]      the 2.6.2 capture, same command - the control replay
#   quit_at <n> [f]    replay 3.1.1 and stop after frame n (the bisect step)
#   dump_range <a-b> [f] gfxrecon-convert of the 3.1.1 capture for frames a-b (convert's numbering is
#                      zero-indexed and inclusive)
#   all      facts, chain, cap311, cap262, info (~8 min: 180 s and 90 s of game)
#
# A capture step's verdict is LOST/ALIVE as the library classifies it, with these additions:
#   NOTREACHED no GFXReconstruct log file: the capture layer did not load in the game's process
#   NOCAPTURE  the layer loaded and wrote no capture file
#   UNREADABLE gfxrecon-info cannot parse the file (a capture nothing can be learned from)
#   EMPTY      the capture parses but holds 0 frames: the layer was below the wsi layer, or the game
#              never presented - this is the round 137 failure, and the chain line says which
#   CHAINWRONG the loader chain in the Proton log puts the capture layer below the wsi layer
#
# The game's own two DLLs are moved to $root/orig and put back by the trap (EXIT INT TERM HUP).
# Nothing outside ~/cbt/r138 is written, except the two DLLs in the game directory, Steam, its log,
# and Proton's user_settings.py (written for VK_LOADER_DEBUG, removed at the end of every step).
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
    echo "usage: $0 [ll|facts|chain|cap311|cap262|all|info [file]|tiny|tiny_below|tiny_above|replay311 [file]|replay311_win [file]|replay262 [file]|quit_at <frame> [file]|dump_range <a-b> [file]]" >&2
    exit 2
}

# shellcheck disable=SC1090
. "$DESK_LIB"

gfxr=$root/gfxr
gf_layer=$gfxr/layer
gf_bin=$gfxr/bin
gf_layer_name=VK_LAYER_LUNARG_gfxreconstruct
wsi_layer_name=VK_LAYER_window_system_integration
placed_layer_name=VK_LAYER_XDESX_wine_placed
cap=$root/capture
implicit_dir=$root/implicit
# The no-window test client and its stand-in for the wsi layer's one structural habit (see tiny_*).
tiny_src=$root/headless-swapchain.c
tiny_bin=$root/headless-swapchain
testwsi_src=$root/testwsi.c
testwsi_dir=$root/testwsi
testwsi_layer=$testwsi_dir/libVkLayer_testwsi.so
testwsi_name=VK_LAYER_XDESX_testwsi
# The control capture stops here: 600 frames is ~10 s of the title screen, and the layer closes the
# file at that boundary, so the control cannot be cut by the kill that ends the step.
cap262_frames=${CAP262_FRAMES:-1-600}
cap_extra=${CAP_EXTRA:-}
proton_dir="$steam_dir/compatibilitytools.d/DroidDeck-Proton 11-14.2"
us_file=$proton_dir/user_settings.py
us_marker='# written by ~/cbt/r138/desk.sh'
us_made=0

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
# screen that DXVK never presented is not a measurement), then this round's own version test (the
# library compares the whole line, and Proton's DXVK prints a fork tag: v3.1.1-235-g<hash>-GE-Proton).
classify_step_lib=$(declare -f classify_step | sed '1s/classify_step/classify_step_lib/')
eval "$classify_step_lib"
classify_step() {
    classify_step_lib "$@"

    local log=$out/$step.proton.log swap='' got

    if [ -n "${want_version:-}" ]; then
        got=$(sed -n 's/^info:  DXVK: *//p' "$log" 2>/dev/null | head -1)
        case $got in
            v"$want_version"|v"$want_version"-*) : ;;
            *)  SVERDICT=MISMATCH
                VERDICT="MISMATCH - DXVK $want_version was placed, the log says ${got:-nothing}; this step measured nothing"
                LAST_LOST=0; LAST_DEAD=1 ;;
        esac
    fi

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

# --- Proton's user_settings.py: the only way loader debug reaches the game's process --------------
# Proton imports this file inside the container just before wine starts. One owner per step: the file
# carries this script's marker, it is removed at the end of every step and by the trap, and a file
# without the marker (someone else's) is never written over.
us_ours() {
    [ -f "$us_file" ] || return 1
    head -1 "$us_file" 2>/dev/null | grep -qF "$us_marker"
}

us_remove() {
    us_ours || { us_made=0; return 0; }
    rm -f "$us_file" "$proton_dir"/__pycache__/user_settings*.pyc
    us_made=0
}

us_write() {
    if [ -f "$us_file" ]; then
        if us_ours; then
            log "    a leftover user_settings.py of this script's own from an earlier step: removed"
            rm -f "$us_file" "$proton_dir"/__pycache__/user_settings*.pyc
        else
            log "    $us_file exists (not ours) - no VK_LOADER_DEBUG this run"
            return 0
        fi
    fi
    mkdir -p "$proton_dir" 2>/dev/null
    {
        printf '%s\n' "$us_marker" '# removed at the end of the step (and by the trap)'
        printf 'user_settings = {\n'
        printf '    "VK_LOADER_DEBUG": "error,layer",\n'
        printf '}\n'
    } >"$us_file" 2>/dev/null || { log "    STOP: cannot write $us_file"; return 1; }
    us_made=1
    rm -f "$proton_dir"/__pycache__/user_settings*.pyc
    log "    loader debug via Proton's user_settings.py (removed at the end of the step)"
}

cleanup138() {
    local rc=$?
    [ "${ran_game:-0}" = 1 ] && stop_game
    if [ "${took:-0}" = 1 ]; then
        if restore_orig; then printf 'the game directory holds its own DLLs again\n' >>"$out/trap.txt" 2>/dev/null
        else printf 'STOP: could not put the original DLLs back, they are in %s/orig\n' "$root" >>"$out/trap.txt" 2>/dev/null; fi
    fi
    us_remove
    return $rc
}
trap cleanup138 EXIT INT TERM HUP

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

# The capture layer as an *implicit* layer, so the loader inserts it above the installed wsi layer.
# Written here rather than shipped: library_path is this round's absolute path.
gf_write_implicit() {
    mkdir -p "$implicit_dir" || return 1
    cat >"$implicit_dir/VkLayer_gfxreconstruct.json" <<JSON
{
    "file_format_version": "1.2.0",
    "layer": {
        "name": "$gf_layer_name",
        "type": "GLOBAL",
        "library_path": "$gf_layer/libVkLayer_gfxreconstruct.so",
        "api_version": "1.4.341",
        "implementation_version": "1",
        "description": "GFXReconstruct capture layer, implicit so the loader puts it above $wsi_layer_name (round 138)",
        "introduction": "Intercepts Vulkan API calls and logs them to a capture file.",
        "platforms": [ "LINUX", "ANDROID" ],
        "status": "STABLE",
        "device_extensions": [
            {
                "name": "VK_EXT_tooling_info",
                "spec_version": "1",
                "entrypoints": [ "vkGetPhysicalDeviceToolPropertiesEXT" ]
            }
        ],
        "disable_environment": {
            "XDESX_NO_GFXR_CAPTURE": "1"
        }
    }
}
JSON
    printf '  implicit manifest  %s/VkLayer_gfxreconstruct.json (%s)\n' "$implicit_dir" "$(sha256 "$implicit_dir/VkLayer_gfxreconstruct.json" | cut -c1-16)"
}

# gfxrecon-info's own summary, and the numbers a verdict needs: does the file parse, how many frames
# did it record, how big is it.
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
        echo "  compression   $(sed -n 's/^[[:space:]]*Compression format: *//p' "$out/$tag.info.txt" | head -1)"
        echo "  exe           $(sed -n 's/^[[:space:]]*Application exe name: *//p' "$out/$tag.info.txt" | head -1)"
        echo "  device        $(sed -n 's/^[[:space:]]*Device name: *//p' "$out/$tag.info.txt" | head -1), target API ${tgt:-?}"
        # A cut capture is expected this round (the game is killed): say what the reader made of the tail.
        grep -a -m1 'Incomplete block at end of file' "$out/$tag.info.txt" | sed 's/^/  tail          /'
    } | tee -a "$summary"
    FRAMES=${frames:-0}
    SIZE=$size
    return $size_ok
}

# The loader's own account of the chain, from the game's Proton log (VK_LOADER_DEBUG=layer through
# user_settings.py). The block's order is application first. Prints the chain and sets CHAIN_POS.
chain_order_of() {
    grep -a 'LAYER:  *VK_LAYER_' "$1" 2>/dev/null | sed 's/.*LAYER:  *//; s/[[:space:]]*$//' | head -8
}

chain_verdict() {
    local log=$1 order g w
    # The log carries one block per chain (instance, device): keep the first block only, by dropping
    # the names that already appeared.
    order=$(chain_order_of "$log" | awk '!seen[$0]++')
    g=$(printf '%s\n' "$order" | grep -n "^$gf_layer_name$" | head -1 | cut -d: -f1)
    w=$(printf '%s\n' "$order" | grep -n "^$wsi_layer_name$" | head -1 | cut -d: -f1)
    CHAIN_POS=none
    [ -n "$order" ] || return 0
    if [ -n "$g" ] && [ -n "$w" ]; then
        if [ "$g" -lt "$w" ]; then CHAIN_POS=above; else CHAIN_POS=below; fi
    fi
    printf '%s\n' "$order" | sed 's/^/      /' | tee -a "$summary"
}

# What the capture step did: did the layer load, in which position, is the file readable, does it
# hold frames, and what does DXVK's own log say about the device.
capture_report() {
    local st=$1 log=$out/$1.capture.log f
    local n=0 first='' lost=0 info_rc=0

    if [ ! -f "$log" ]; then
        SVERDICT=NOTREACHED
        VERDICT="NOT REACHED - GFXReconstruct wrote no log at $log, so the capture layer never loaded in the game's process; this step recorded nothing"
        result "$st" "$VERDICT"
        return 0
    fi
    n=$(grep -ac . "$log" 2>/dev/null || true); : "${n:=0}"
    lost=$(grep -ac 'VK_ERROR_DEVICE_LOST' "$out/$st.proton.log" 2>/dev/null || true); : "${lost:=0}"

    {
        echo "=== $st: the capture"
        echo "  layer log     $log ($n lines)"
    } | tee -a "$summary"
    echo "  layer chain   (application first, from $out/$st.proton.log)" | tee -a "$summary"
    chain_verdict "$out/$st.proton.log"
    case $CHAIN_POS in
        above) echo "  capture vs wsi above the wsi layer (what this round needs)" | tee -a "$summary" ;;
        below) echo "  capture vs wsi BELOW the wsi layer - the round 137 failure; the capture cannot hold the swapchain" | tee -a "$summary" ;;
        none)  echo "  capture vs wsi no chain in the log (VK_LOADER_DEBUG did not reach the game)" | tee -a "$summary" ;;
    esac
    grep -a 'GetWrapper()\|GetWrappedId()' "$log" 2>/dev/null | head -3 | cut -c1-200 | sed 's/^/      /' | tee -a "$summary"

    f=$(capture_path "$st")
    if [ -z "$f" ] || [ ! -s "$f" ]; then
        result "$st" "NOCAPTURE - the layer loaded but wrote no capture file under $cap (DXVK loss ${lost}x)"
        return 0
    fi
    gf_info "$f" "$st"; info_rc=$?
    if [ "$info_rc" -ne 0 ]; then
        result "$st" "UNREADABLE - gfxrecon-info exited $info_rc on $(basename -- "$f") (see $out/$st.info.txt); a capture nothing can be learned from"
        return 0
    fi
    if [ "${FRAMES:-0}" -eq 0 ]; then
        result "$st" "EMPTY - the capture parses but holds 0 frames$( [ "$CHAIN_POS" = below ] && echo ' (the capture layer was below the wsi layer: the swapchain calls never reached it)' ), DXVK loss ${lost}x; $(basename -- "$f")"
        return 0
    fi
    if [ "$CHAIN_POS" = below ]; then
        SVERDICT=CHAINWRONG
        result "$st" "CHAINWRONG - ${FRAMES} frame(s) captured, but the loader put the capture layer BELOW the wsi layer; the swapchain is not in the file"
        return 0
    fi
    result "$st" "CAPTURED - ${FRAMES} frame(s), $(awk -v b="$SIZE" 'BEGIN{printf "%.1f MiB", b/1048576}') uncompressed, DXVK loss ${lost}x; $(basename -- "$f")"
}

# --- the capture steps --------------------------------------------------------------------------
# The environment every capture step needs, in one function so both steps are provably the same
# except for DXVK. No compression: the process is killed at the end of the step (or when its device
# dies), and an uncompressed capture is readable up to its last complete packet (measured, see the
# header). Flush after every packet, so that "last complete packet" is as late as possible.
cap_env() {
    local st=$1
    printf '%s\n' \
        "VK_ADD_IMPLICIT_LAYER_PATH=$implicit_dir" \
        "VK_INSTANCE_LAYERS=$placed_layer_name" \
        "GFXRECON_CAPTURE_FILE=$cap/$st.gfxr" \
        "GFXRECON_CAPTURE_FILE_TIMESTAMP=0" \
        "GFXRECON_CAPTURE_FILE_FLUSH=1" \
        "GFXRECON_CAPTURE_COMPRESSION_TYPE=none" \
        "GFXRECON_LOG_LEVEL=info" \
        "GFXRECON_LOG_FILE=$out/$st.capture.log" \
        "GFXRECON_LOG_FILE_FLUSH_AFTER_WRITE=1"
}

# The capture a step wrote: its own name, or - when a frame range was asked for - the name
# gfxreconstruct makes of it ("<base>_frames_<first>_through_<last>.gfxr").
capture_path() {
    local st=$1 f
    if [ -s "$cap/$st.gfxr" ]; then echo "$cap/$st.gfxr"; return 0; fi
    for f in "$cap/$st"_frames_*.gfxr; do
        [ -s "$f" ] || continue
        echo "$f"
        return 0
    done
    return 0
}

cap_clean() {
    local st=$1 f
    rm -f "$cap/$st.gfxr"
    for f in "$cap/$st"_frames_*.gfxr; do [ -e "$f" ] && rm -f "$f"; done
    rm -f "$out/$st.capture.log" "$out/$st.info.txt"
    return 0
}

cap_run() {
    local st=$1 what=$2
    shift 2
    local -a envs=()
    local line
    cap_clean "$st"
    while IFS= read -r line; do envs+=("$line"); done < <(cap_env "$st")
    while [ $# -gt 0 ]; do envs+=("$1"); shift; done
    [ -n "$cap_extra" ] && envs+=("$cap_extra")
    gf_write_implicit | tee -a "$summary"
    us_write
    run_step "$st" "$what" "${envs[@]}"
    capture_report "$st"
    us_remove
}

cap311() {
    take_orig || { result cap311 "STOP - the game directory is not in the state this run expects"; return 0; }
    # The game's two DLLs are aside, so Proton's own DXVK 3.1.1 is the one that loads. The tag it
    # prints is a fork's ("v3.1.1-235-g<hash>-GE-Proton(dirty)"), which the classifier accepts.
    want_version=3.1.1
    cap_run cap311 "Proton's own DXVK 3.1.1, capture layer above the wsi layer, whole run captured"
    want_version=
}

cap262() {
    restore_orig || { result cap262 "STOP - the game's own DLLs are not in $root/orig"; return 0; }
    log "    the game's own DXVK is back in place"
    want_version=2.6.2
    game_wait=${GAME_WAIT_262:-90}
    # A frame range, so the layer closes the file at a frame boundary before the step ends.
    cap_run cap262 "the game's own DXVK 2.6.2, same capture, frames $cap262_frames then closed (the control)" \
            "GFXRECON_CAPTURE_FRAMES=$cap262_frames"
    game_wait=${GAME_WAIT:-180}
    want_version=
}

# --- replay ------------------------------------------------------------------------------------
# Replay runs the recorded calls on the same vendor driver with wine_placed in the chain: the capture
# contains VK_EXT_map_memory_placed, which only wine_placed can honour here (the vendor ICD offers
# VK_KHR_map_memory2 but not the placed extension); upstream gfxreconstruct drops the address, the
# build in $gfxr keeps it (linux/vendor-wsi/gfxr/build.sh).
replay_env() {
    printf '%s\n' \
        "XDESX_WINE_PLACED=1" \
        "VK_LAYER_PATH=${XDESX_GPU_DIR:?}/placed" \
        "VK_INSTANCE_LAYERS=$placed_layer_name" \
        "XDESX_GPU_DIAGNOSTICS=1"
}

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
    loss=$(grep -ac 'VK_ERROR_DEVICE_LOST' "$out/$tag.log" 2>/dev/null || true); : "${loss:=0}"
    fatal=$(grep -a -m1 '^\[gfxrecon\] FATAL\|Replay has encountered a fatal error' "$out/$tag.log" 2>/dev/null | cut -c1-200)
    {
        echo "=== $tag: gfxrecon-replay $* $(basename -- "$file")"
        echo "  exit          $rc"
        echo "  device lost   $loss line(s) of VK_ERROR_DEVICE_LOST"
        echo "  last frame    $(grep -a 'End timer' "$out/$tag.log" | tail -1 | sed 's/.*Frame: *//; s/) .*//')"
        echo "  DD_PLACED     $(grep -ac 'DD_PLACED map size' "$out/$tag.log" 2>/dev/null || true) placed map(s), $(grep -ac 'DD_PLACED device active' "$out/$tag.log" 2>/dev/null || true) device(s)"
        [ -n "$fatal" ] && echo "  fatal         $fatal"
    } | tee -a "$summary"
    case $rc in
        0)  if [ "$loss" -gt 0 ]; then
                SVERDICT=REPRODUCED
                result "$tag" "REPRODUCED - the replay ended cleanly but VK_ERROR_DEVICE_LOST is in its log (${loss}x); same loss, no game"
            else
                SVERDICT=SURVIVED
                result "$tag" "SURVIVED - the replay ran to the end of the capture and the device stayed up"
            fi ;;
        *)  if [ "$loss" -gt 0 ]; then
                SVERDICT=REPRODUCED
                result "$tag" "REPRODUCED - the device was lost in the replay (exit $rc, ${loss} line(s)); same loss, no game"
            else
                SVERDICT=BROKEN
                result "$tag" "BROKEN - the replay failed before the device was lost (exit $rc): ${fatal:-see $out/$tag.log}"
            fi ;;
    esac
}

cap_path() {
    local f=${1:-}
    [ -n "$f" ] || f=$(capture_path cap311)
    [ -n "$f" ] || f=$cap/cap311.gfxr
    echo "$f"
}

replay_offscreen() {
    # No window: gfxreconstruct makes the surface and swapchain handles fake and drops presents, while
    # the draws, dispatches and copies run unchanged on the GPU. --sync waits after each submission so
    # the frame the device dies in is the last one the log names.
    #
    # DISABLE_WSI_LAYER=1: the capture is taken ABOVE the wsi layer this round, so its swapchain calls
    # are the application's. Replaying them with the wsi layer in the chain would make that layer
    # build its own AHB swapchain again (and it needs the phone's X server, which a replay is not
    # using). The vendor ICD offers VK_KHR_xlib_surface/xcb_surface itself, so nothing is lost.
    replay_extra=DISABLE_WSI_LAYER=1
    replay_run "$1" "$2" --swapchain offscreen --sync
    replay_extra=
}

replay_windowed() {
    need_display "$1" || return 0
    # A real X11 window. The wsi layer stays out unless REPLAY_WSI=1: the capture already holds the
    # application's own swapchain calls, and this layer would build an AHB swapchain of its own.
    if [ -n "${REPLAY_WSI:-}" ]; then replay_extra=; else replay_extra=DISABLE_WSI_LAYER=1; fi
    replay_run "$1" "$2" --sync
    replay_extra=
}

# --- info, chain, tiny, convert ------------------------------------------------------------------
info_mode() {
    local f=${1:-}
    gf_present || { result info "STOP - the replay tools are not staged"; return 0; }
    if [ -n "$f" ]; then
        gf_info "$f" "info-$(basename -- "$f")"
        local rc=$?
        result info "$(basename -- "$f"): ${FRAMES:-0} frame(s), $SIZE bytes, gfxrecon-info exit $rc"
        return 0
    fi
    local s n=0
    for s in cap311 cap262; do
        f=$(capture_path "$s")
        if [ -n "$f" ] && [ -s "$f" ]; then gf_info "$f" "$s"; n=$((n + 1)); else log "    no capture for $s in $cap"; fi
    done
    result info "$n capture file(s) in $cap (see summary above and $out/*.info.txt)"
}

# The chain this round's capture environment produces, without a game: vulkaninfo creates an instance
# and a device, and the loader's own debug output names the order.
chain_mode() {
    gf_present || { result chain "STOP - the replay tools are not staged"; return 0; }
    command -v vulkaninfo >/dev/null || { result chain "STOP - no vulkaninfo in the guest"; return 0; }
    gf_write_implicit | tee -a "$summary"
    log "--- chain: the loader's layer order with this round's capture environment"
    env VK_ADD_IMPLICIT_LAYER_PATH="$implicit_dir" \
        VK_INSTANCE_LAYERS="$placed_layer_name" \
        VK_LAYER_PATH="$XDESX_GPU_DIR/placed" \
        VK_LOADER_DEBUG=layer \
        timeout 120 vulkaninfo --summary >"$out/chain.log" 2>&1
    local rc=$?
    echo "  vulkaninfo exit $rc" | tee -a "$summary"
    echo "  layer chain   (application first)" | tee -a "$summary"
    chain_verdict "$out/chain.log"
    case $CHAIN_POS in
        above) result chain "the capture layer is ABOVE $wsi_layer_name (what this round needs), see $out/chain.log" ;;
        below) result chain "BROKEN - the capture layer is BELOW $wsi_layer_name; a capture from this order cannot hold the swapchain" ;;
        *)     result chain "UNKNOWN - the loader named neither layer; see $out/chain.log" ;;
    esac
}

# The no-window test: a client that presents (headless surface), and a stand-in layer that owns
# vkCreateSwapchainKHR the way the wsi layer does. Twice: with the capture layer below it (round 137's
# order - no swapchain in the capture, 0 frames) and above it (this round's - swapchain recorded,
# frames, replay). Neither needs the game, the owner, or an X display.
tiny_build() {
    command -v gcc >/dev/null || { log "STOP: no gcc in the guest"; return 1; }
    [ -f "$root/include/vulkan/vulkan.h" ] || { log "STOP: no Vulkan headers under $root/include"; return 1; }
    if [ ! -x "$tiny_bin" ] || [ "$tiny_src" -nt "$tiny_bin" ]; then
        gcc -O1 -I"$root/include" -o "$tiny_bin" "$tiny_src" /usr/lib/aarch64-linux-gnu/libvulkan.so.1 >>"$out/build.txt" 2>&1 || {
            log "STOP: the test client did not build (see $out/build.txt)"; return 1; }
    fi
    if [ ! -f "$testwsi_layer" ] || [ "$testwsi_src" -nt "$testwsi_layer" ]; then
        gcc -O1 -shared -fPIC -I"$root/include" -o "$testwsi_layer" "$testwsi_src" >>"$out/build.txt" 2>&1 || {
            log "STOP: the test layer did not build (see $out/build.txt)"; return 1; }
    fi
    return 0
}

tiny_one() {
    local tag=$1 order=$2 frames=$3 f rc
    gf_present || return 1
    cap_clean "tiny-$tag"
    log "--- tiny_$tag: capture $order (client --frames $frames)"
    env VK_LAYER_PATH="$testwsi_dir:$gf_layer" \
        VK_INSTANCE_LAYERS="$order" \
        GFXRECON_CAPTURE_FILE="$cap/tiny-$tag.gfxr" GFXRECON_CAPTURE_FILE_TIMESTAMP=0 \
        GFXRECON_CAPTURE_FILE_FLUSH=1 GFXRECON_CAPTURE_COMPRESSION_TYPE=none \
        GFXRECON_LOG_LEVEL=info GFXRECON_LOG_FILE="$out/tiny-$tag.capture.log" \
        timeout 120 "$tiny_bin" --recreate --frames "$frames" >"$out/tiny-$tag.client.log" 2>&1
    rc=$?
    {
        echo "=== tiny_$tag: $order, client exit $rc"
        echo "  client        $(grep -c ' PASS ' "$out/tiny-$tag.client.log" 2>/dev/null || true) PASS step(s), $(grep -c ' FAIL ' "$out/tiny-$tag.client.log" 2>/dev/null || true) FAIL"
    } | tee -a "$summary"
    f=$cap/tiny-$tag.gfxr
    [ -s "$f" ] || { result "tiny_$tag" "NOCAPTURE - no capture at $f"; return 1; }
    gf_info "$f" "tiny-$tag"
    TINY_FRAMES=${FRAMES:-0}
    return 0
}

tiny_mode() {
    local only=${1:-both}
    mkdir -p "$cap" "$out"
    tiny_build || { result tiny "STOP - the test client did not build"; return 0; }
    local ok=1
    if [ "$only" = both ] || [ "$only" = below ]; then
        tiny_one below "$testwsi_name:$gf_layer_name" 4 || ok=0
        local sc_below=0
        "$gf_bin/gfxrecon-convert" --output "$out/tiny-below.json" "$cap/tiny-below.gfxr" >"$out/tiny-below.convert.log" 2>&1
        sc_below=$(grep -c '"name": "vkCreateSwapchainKHR"' "$out/tiny-below.json" 2>/dev/null || true)
        echo "  swapchain     ${sc_below:-0} vkCreateSwapchainKHR in the capture (the layer's swapchain never reached the capture layer)" | tee -a "$summary"
        if [ "${TINY_FRAMES:-0}" -eq 0 ] && [ "${sc_below:-0}" -eq 0 ]; then
            result tiny_below "REPRODUCED - the capture layer below a swapchain-owning layer recorded 0 frames and no vkCreateSwapchainKHR; exactly the round 137 capture"
        else
            result tiny_below "UNEXPECTED - ${TINY_FRAMES} frame(s) and ${sc_below:-0} swapchain creation(s) captured with the layers in round 137's order; the diagnosis does not hold"
            ok=0
        fi
        grep -a -m2 'GetWrapper()' "$out/tiny-below.capture.log" 2>/dev/null | cut -c1-160 | sed 's/^/      /' | tee -a "$summary"
    fi
    if [ "$only" = both ] || [ "$only" = above ]; then
        tiny_one above "$gf_layer_name:$testwsi_name" 6 || ok=0
        local sc_above=0
        "$gf_bin/gfxrecon-convert" --output "$out/tiny-above.json" "$cap/tiny-above.gfxr" >"$out/tiny-above.convert.log" 2>&1
        sc_above=$(grep -c '"name": "vkCreateSwapchainKHR"' "$out/tiny-above.json" 2>/dev/null || true)
        echo "  swapchain     ${sc_above:-0} vkCreateSwapchainKHR in the capture" | tee -a "$summary"
        if [ "${TINY_FRAMES:-0}" -gt 0 ] && [ "${sc_above:-0}" -gt 0 ]; then
            replay_extra=DISABLE_WSI_LAYER=1
            replay_run tiny-above-replay "$cap/tiny-above.gfxr" --swapchain offscreen --sync
            replay_extra=
            if [ "${SVERDICT:-}" = SURVIVED ]; then
                result tiny_above "FIXED - ${TINY_FRAMES} frame(s) captured with the capture layer above, the swapchain in the file, and the replay ran to the end"
            else
                result tiny_above "CAPTURED but the replay is ${SVERDICT:-unknown} - see $out/tiny-above-replay.log"
            fi
        else
            result tiny_above "BROKEN - ${TINY_FRAMES} frame(s) and ${sc_above:-0} swapchain creation(s) with the capture layer above; the ordering fix did not take"
            ok=0
        fi
    fi
    [ "$ok" = 1 ] || log "    (one of the two tiny runs did not do what this round expects - see $out/tiny-*.log)"
    return 0
}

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
        echo "=== round 138: GFXReconstruct, placed above the wsi layer"
        echo "  tools         $gf_bin ($(gf_version))"
        echo "  layer         $gf_layer/libVkLayer_gfxreconstruct.so ($(sha256 "$gf_layer/libVkLayer_gfxreconstruct.so" | cut -c1-16)), manifest present: $([ -f "$gf_layer/VkLayer_gfxreconstruct.json" ] && echo yes || echo no)"
        echo "  implicit      $implicit_dir ($([ -f "$implicit_dir/VkLayer_gfxreconstruct.json" ] && echo present || echo 'written by each capture step'))"
        echo "  wsi layer     ${XDESX_GPU_DIR:-<no vendor session>}/libVkLayer_window_system_integration.so ($(sha256 "${XDESX_GPU_DIR:-/nonexistent}/libVkLayer_window_system_integration.so" 2>/dev/null | cut -c1-16))"
        echo "  placed        ${XDESX_GPU_DIR:-<no vendor session>}/placed/libxdesx-wine-placed.so ($(sha256 "${XDESX_GPU_DIR:-/nonexistent}/placed/libxdesx-wine-placed.so" 2>/dev/null | cut -c1-16))"
        echo "  test client   $tiny_bin $([ -x "$tiny_bin" ] && echo present || echo 'built by tiny')"
        echo "  captures      $(ls -l "$cap"/*.gfxr 2>/dev/null | awk '{printf "%s (%s bytes) ", $9, $5}')"
        echo "  capture extra ${cap_extra:-<none>}"
        echo "  control frames $cap262_frames (the layer closes the file there)"
    } | tee -a "$summary"
}

mkdir -p "$out" "$cap" || exit 1
: >"$summary"

vendor_session || { echo "not a vendor session - switch to the Qualcomm driver first" >&2; exit 1; }

case "${1:-all}" in
    ll)     ll_mode; facts_gfxr ;;
    facts)  facts; facts_gfxr ;;
    chain)  chain_mode ;;
    cap311) need_display cap311 && build_paint && cap311 ;;
    cap262) need_display cap262 && build_paint && cap262 ;;
    all)
        need_display all && build_paint || exit 1
        facts
        facts_gfxr
        chain_mode
        cap311
        cap262
        info_mode
        ;;
    info)   info_mode "${2:-}" ;;
    tiny)       tiny_mode both ;;
    tiny_below) tiny_mode below ;;
    tiny_above) tiny_mode above ;;
    replay311)     replay_offscreen replay311 "$(cap_path "${2:-}")" ;;
    replay311_win) replay_windowed  replay311_win "$(cap_path "${2:-}")" ;;
    replay262)     replay_offscreen replay262 "$(cap_path "${2:-}")" ;;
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
