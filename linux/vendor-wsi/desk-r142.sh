#!/bin/bash
# Round 142 - why DXVK 3.1.1 exits at its first allocation under the capture layer, and the one option
# that lets it allocate again.
#
# Round 138 put the capture layer where it belongs (above the window-system-integration layer) and the
# control captured 600 frames with DXVK 2.6.2 - but the 3.1.1 step (cap311) ended after 17 s with no
# picture, no device loss and a capture holding 0 frames and 0 allocations. Its Proton log has the answer
# one line wide:
#
#     err:vulkan:vkAllocateMemory Exception 0xc0000005 in Unix call.
#
# and the layer's own log is silent about it because the call never returned. The difference between the
# two steps, measured from their logs and not guessed: DXVK 3.1.1 prints `bufferDeviceAddress : 1`,
# DXVK 2.6.2 prints `bufferDeviceAddress : 0`. That is the one feature that makes the capture layer
# change vkAllocateMemory:
#
#   framework/graphics/vulkan_device_util.cpp  EnableRequiredBufferDeviceAddressFeatures: when the app
#       enabled bufferDeviceAddress and the device reports bufferDeviceAddressCaptureReplay (this vendor
#       ICD does: `vulkaninfo` says true), the layer turns the capture-replay half ON at vkCreateDevice.
#   framework/encode/vulkan_capture_manager.cpp  OverrideAllocateMemory: with that feature on, the layer
#       adds VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT to the app's VkMemoryAllocateFlagsInfo
#       and then asks the driver for the allocation's opaque capture address.
#
# On this stack the added bit cannot be honoured for the memory DXVK gets. DXVK's buffers come from
# memory types 1 and 4 (its own log: `Memory type mask for buffer resources: 0x12`), which are exactly
# the placed layer's blob types (its own line: `blob_types=00000012`), and the placed layer satisfies
# those by importing an AHardwareBuffer. An import has no device address to keep:
#
#     vkAllocateMemory, type 4, flags DEVICE_ADDRESS | DEVICE_ADDRESS_CAPTURE_REPLAY -> VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS
#     vkAllocateMemory, type 4, flags DEVICE_ADDRESS                               -> VK_SUCCESS
#
# (measured with probes/capture-replay-probe.c in the guest, four shapes, see `probe` below; the same
# call on a memory type that is not a blob type - 0 or 3 - succeeds with the bit set, so the driver is
# fine and the import is what cannot do it).
#
# So under the capture layer a DXVK that enables bufferDeviceAddress cannot allocate anything at all, and
# the game is gone before its first frame - which is exactly round 138's cap311. The fix is one option,
# set by every capture step here:
#
#     GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY=1
#
# read by the round 142 build of the layer (linux/vendor-wsi/gfxr/build.sh): it leaves
# bufferDeviceAddressCaptureReplay as the application asked for it, so no capture-replay bit is added and
# vkAllocateMemory is the call the game really makes. What is given up is only the opaque capture
# addresses; every call and every address the application used is still recorded, and the replay side
# switches itself to address replacement when a capture has no capture-replay addresses
# (vulkan_replay_consumer_base.cpp, UseAddressReplacement).
#
# Steps (one Steam restart each, because Steam hands its environment to the game):
#
#   cap311   Proton's own DXVK 3.1.1 (the game's two DLLs moved aside), capture above the wsi layer, the
#            capture-replay fix on, whole run captured - it should now paint, lose its device, and leave a
#            capture with frames up to the loss
#   cap311_off  the same step without the option (the round 138 shape): the A/B, expected EXITED, 0 frames
#   cap262   the game's own DXVK 2.6.2, same capture, frames 1-600 then closed - the control
#
#   ll       what the game directory holds now, and the staged GFXReconstruct build with hashes
#   facts    session, driver, staged tools, layer manifest, screen, the game directory as found
#   chain    the loader's layer chain with this round's capture environment, no game, no owner
#   probe    probes/capture-replay-probe in four shapes - the round's own diagnosis, no game, no owner:
#            placed only / capture+placed without the option / with it / on a device-local blob type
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
#   all      facts, chain, probe, vcheck, then cap311, cap311_off, cap262, info (~6 min: 60 s + 60 s + 90 s
#            of game). All the no-display checks run first, so a run in the wrong terminal still says what it
#            found before it refuses.
#
# A capture step's verdict is LOST/ALIVE as the library classifies it, with these additions:
#   NOTREACHED no GFXReconstruct log file: the capture layer did not load in the game's process
#   NOCAPTURE  the layer loaded and wrote no capture file
#   UNREADABLE gfxrecon-info cannot parse the file (a capture nothing can be learned from)
#   EMPTY      the capture parses but holds 0 frames: the layer was below the wsi layer, the game never
#              presented, or it died before its first frame (the round 138 failure)
#   NOTAPPLIED frames were recorded but the layer's log has no line about
#              GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY, so the option did not reach the game's process
#   CHAINWRONG the loader chain in the Proton log puts the capture layer below the wsi layer
#
# The game's own two DLLs are moved to $root/orig and put back by the trap (EXIT INT TERM HUP).
# Nothing outside ~/cbt/r142 is written, except the two DLLs in the game directory, Steam, its log,
# and Proton's user_settings.py (written for VK_LOADER_DEBUG, removed at the end of every step).
set -u

# The script's own directory, not $HOME: the desktop terminal that runs this runs as fake root with
# HOME=/root, and everything this round needs lives beside the script.
here=$(cd -- "$(dirname -- "$0")" && pwd)
cbt=$(dirname -- "$here")
root_dir=${ROOT:-$here}
export ROOT=$root_dir
# 60 s: the game paints its title screen, loses its device ~8.5 s after its queue starts (round 132) and
# the capture has to be complete up to that point - longer only makes a bigger file.
export GAME_WAIT=${GAME_WAIT:-60}
export PAINT_C=${PAINT_C:-$cbt/r126/paint.c}
export DESK_LIB=${DESK_LIB:-$cbt/r126/desk-lib.sh}

usage() {
    echo "usage: $0 [ll|facts|chain|probe|capenv|vcheck [logdir]|cap311|cap311_off|cap262|all|info [file]|tiny|tiny_below|tiny_above|replay311 [file]|replay311_win [file]|replay262 [file]|quit_at <frame> [file]|dump_range <a-b> [file]]" >&2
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
# Round 142: the one option this round adds. Left out on purpose in the probe's third shape, so the
# failure it fixes is measured in the same session it is fixed in.
replay_addr_off=GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY=1
# The probe that makes the allocation the capture layer used to break (probes/capture-replay-probe.c).
probe_src=$root/capture-replay-probe.c
probe_bin=$root/bin/capture-replay-probe
# The memory type the placed layer imports as an AHardwareBuffer, from the driver's own numbers: type 1
# is device-local, type 4 host-visible, and blob_types=0x12 in the game's log names exactly those two.
probe_type=${PROBE_TYPE:-4}
proton_dir="$steam_dir/compatibilitytools.d/DroidDeck-Proton 11-14.2"
us_file=$proton_dir/user_settings.py
us_marker='# written by ~/cbt/r142/desk.sh'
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

# Every `DXVK: v...` line of the Proton log, deduplicated: one PROTON_LOG covers every process of the
# prefix, so Proton's own DXVK (the Media Foundation device) contributes a line of its own next to the
# game's.
dxvk_lines() {
    sed -n 's/^info:  DXVK: *\(v[0-9][0-9A-Za-z.();_%-]*\)[[:space:]]*$/\1/p' "$1" 2>/dev/null | awk '!seen[$0]++'
}

# Is the version this step placed among them? A prefix, because Proton's DXVK prints a fork tag
# ("v3.1.1-235-g<hash>-GE-Proton(dirty)") where a release prints just its version.
version_check() {
    local log=$1 want=$2 line
    while IFS= read -r line; do
        case $line in
            v"$want"|v"$want"-*) return 0 ;;
        esac
    done < <(dxvk_lines "$log")
    return 1
}

# The library's verdict, then the facts ALIVE has to be earned with (round 132's rule, kept: a title
# screen that DXVK never presented is not a measurement), then this round's own version test.
#
# Round 138's version test took the *first* `DXVK: v...` line of the Proton log and compared it, so the
# cap262 control was called a MISMATCH: Proton's own DXVK (3.1.1, the Media Foundation device) prints its
# line before the game's own 2.6.2 does. Any of the lines may be the game's, so any of them may match -
# `vcheck` below exercises exactly this against round 138's saved logs.
#
# The limit this leaves: a step that placed 2.6.2 in a prefix whose log also names 3.1.1 is accepted on
# the strength of the 2.6.2 line, and the other line cannot be proven to be the Media Foundation device's
# from the log alone. The step's `dxvk lines` line prints all of them, and the file's hashes (facts/ll)
# say what was actually placed.
classify_step_lib=$(declare -f classify_step | sed '1s/classify_step/classify_step_lib/')
eval "$classify_step_lib"
classify_step() {
    classify_step_lib "$@"

    local log=$out/$step.proton.log got

    if [ -n "${want_version:-}" ]; then
        got=$(dxvk_lines "$log")
        if ! version_check "$log" "$want_version"; then
            SVERDICT=MISMATCH
            VERDICT="MISMATCH - DXVK $want_version was placed, the log says ${got//$'\n'/ }${got:+ (no line starts with v$want_version)}; this step measured nothing"
            LAST_LOST=0; LAST_DEAD=1
            return 0
        fi
        # One line matched; say which ones were there, so a second DXVK in the process tree is visible.
        if [ "$(printf '%s\n' "$got" | grep -c .)" -gt 1 ]; then
            printf '  dxvk lines    %s (one is this step'"'"'s, the others are Proton'"'"'s own devices)\n' \
                "$(printf '%s' "$got" | tr '\n' ' ')" >>"$out/$step.txt"
        fi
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
    # Round 142: the option only helps if it reached the game's process, and the layer is the only thing
    # that can say so. A layer file without that line is the old build, or a container that dropped the
    # variable - either way the step did not run with the fix.
    OPTION_SEEN=$(grep -ac 'DISABLE_ADDRESS_CAPTURE_REPLAY is set' "$log" 2>/dev/null || true); : "${OPTION_SEEN:=0}"
    echo "  option        GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY: $([ "$OPTION_SEEN" -gt 0 ] && echo 'reached the game'"'"'s process' || echo 'no line in the layer log - it did not')" | tee -a "$summary"
    if [ "${FRAMES:-0}" -eq 0 ]; then
        result "$st" "EMPTY - the capture parses but holds 0 frames$( [ "$CHAIN_POS" = below ] && echo ' (the capture layer was below the wsi layer: the swapchain calls never reached it)' ), DXVK loss ${lost}x; $(basename -- "$f")"
        return 0
    fi
    if [ "$CHAIN_POS" = below ]; then
        SVERDICT=CHAINWRONG
        result "$st" "CHAINWRONG - ${FRAMES} frame(s) captured, but the loader put the capture layer BELOW the wsi layer; the swapchain is not in the file"
        return 0
    fi
    if [ "$OPTION_SEEN" -eq 0 ]; then
        SVERDICT=NOTAPPLIED
        result "$st" "NOTAPPLIED - ${FRAMES} frame(s) captured, but the layer's log has no line about $(printf '%s' "$replay_addr_off" | cut -d= -f1): the option did not reach the game, so this is not a run with the round 142 fix"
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
    local -a e=( "VK_ADD_IMPLICIT_LAYER_PATH=$implicit_dir"
                 "VK_INSTANCE_LAYERS=$placed_layer_name" )
    # The round 142 option, unless a step asked for the round 138 shape (cap311_off sets addr_off empty).
    [ -n "${addr_off-$replay_addr_off}" ] && e+=("${addr_off-$replay_addr_off}")
    e+=( "GFXRECON_CAPTURE_FILE=$cap/$st.gfxr"
         "GFXRECON_CAPTURE_FILE_TIMESTAMP=0"
         "GFXRECON_CAPTURE_FILE_FLUSH=1"
         "GFXRECON_CAPTURE_COMPRESSION_TYPE=none"
         "GFXRECON_LOG_LEVEL=info"
         "GFXRECON_LOG_FILE=$out/$st.capture.log"
         "GFXRECON_LOG_FILE_FLUSH_AFTER_WRITE=1" )
    printf '%s\n' "${e[@]}"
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
    # prints is a fork's ("v3.1.1-235-g<hash>-GE-Proton(dirty)"), which the classifier accepts by prefix.
    want_version=3.1.1
    cap_run cap311 "Proton's own DXVK 3.1.1, capture layer above the wsi layer, capture-replay addresses off, whole run captured"
    want_version=
}

# The round 138 shape, for the A/B: Proton's DXVK 3.1.1 under the same layer and options without
# GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY. Expected: EXITED at ~17 s, no picture, 0 frames - the failure
# this round explains. A run of this next to cap311 is what makes "the option is what changed it" a
# measurement in the game and not only in the probe.
cap311_off() {
    take_orig || { result cap311_off "STOP - the game directory is not in the state this run expects"; return 0; }
    want_version=3.1.1
    addr_off=
    cap_run cap311_off "Proton's own DXVK 3.1.1, the round 138 shape: no GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY"
    addr_off=$replay_addr_off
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
        "XDESK_WINE_PLACED=1" \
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
    # The capture layer is loaded on purpose (that is the order being measured), so it also records this
    # run: give it a file under $out rather than letting it write a default-named capture into the cwd,
    # which is what round 138's chain check left behind.
    env VK_ADD_IMPLICIT_LAYER_PATH="$implicit_dir" \
        VK_INSTANCE_LAYERS="$placed_layer_name" \
        VK_LAYER_PATH="$XDESX_GPU_DIR/placed" \
        GFXRECON_CAPTURE_FILE="$out/chain.gfxr" GFXRECON_CAPTURE_FILE_TIMESTAMP=0 \
        GFXRECON_CAPTURE_COMPRESSION_TYPE=none \
        VK_LOADER_DEBUG=layer \
        timeout 120 vulkaninfo --summary >"$out/chain.log" 2>&1
    local rc=$?
    echo "  vulkaninfo exit $rc, its own capture $(stat -c %s "$out/chain.gfxr" 2>/dev/null || echo 0) bytes (not this round's subject)" | tee -a "$summary"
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

# --- round 142's own instrument: the allocation the capture layer used to break -----------------
# probes/capture-replay-probe.c makes exactly the call the capture layer adds and the placed layer
# answers wrongly, so the diagnosis can be re-measured, and the fix verified, without a game:
#
#   placed          wine_placed in the chain, no capture layer, no option    -> the stack itself works
#   capture-off     capture layer above the wsi layer, option NOT set        -> the round 138 failure
#   capture-on      the same chain, option set                              -> the fix
#   capture-on-t1   the same, on the device-local blob type 1               -> both of DXVK's types
probe_build() {
    command -v gcc >/dev/null || { log "STOP: no gcc in the guest"; return 1; }
    [ -f "$root/include/vulkan/vulkan.h" ] || { log "STOP: no Vulkan headers under $root/include"; return 1; }
    [ -f "$probe_src" ] || { log "STOP: no $probe_src"; return 1; }
    mkdir -p "$(dirname -- "$probe_bin")"
    if [ ! -x "$probe_bin" ] || [ "$probe_src" -nt "$probe_bin" ]; then
        gcc -O1 -I"$root/include" -o "$probe_bin" "$probe_src" /usr/lib/aarch64-linux-gnu/libvulkan.so.1 \
            >>"$out/build.txt" 2>&1 || { log "STOP: the probe did not build (see $out/build.txt)"; return 1; }
    fi
    return 0
}

# One shape. Sets PROBE_ALLOC to the VkResult vkAllocateMemory answered, or to `died` when the probe
# never printed the line after the call (which is what a crash in the call looks like from outside).
probe_one() {
    local tag=$1 mode=$2 type=$3 option=$4
    local log=$out/probe-$tag.log rc
    local -a envs=(XDESK_VENDOR_VULKAN=1 XDESK_WINE_PLACED=1 XDESX_WINE_PLACED=1
                   XDESK_GPU_DIAGNOSTICS=1 VK_LAYER_PATH="$XDESX_GPU_DIR/placed"
                   VK_INSTANCE_LAYERS="$placed_layer_name")
    if [ "$mode" = capture ]; then
        rm -f "$cap/probe-$tag.gfxr" "$out/probe-$tag.capture.log"
        envs+=(VK_ADD_IMPLICIT_LAYER_PATH="$implicit_dir"
               GFXRECON_CAPTURE_FILE="$cap/probe-$tag.gfxr" GFXRECON_CAPTURE_FILE_TIMESTAMP=0
               GFXRECON_CAPTURE_COMPRESSION_TYPE=none GFXRECON_LOG_LEVEL=info
               GFXRECON_LOG_FILE="$out/probe-$tag.capture.log")
    fi
    [ "$option" = on ] && envs+=("$replay_addr_off")
    # --replay 0: the probe makes the call the *application* makes - bufferDeviceAddress on, no
    # capture-replay request - which is DXVK's shape (DXVK never asks for capture replay). Whatever
    # capture-replay flag arrives at the driver in the capture shapes is therefore the layer's, not the
    # probe's, which is the whole point of the measurement.
    env "${envs[@]}" timeout 120 "$probe_bin" --replay 0 --type "$type" >"$log" 2>&1
    rc=$?
    PROBE_ALLOC=$(grep -a 'STEP vkAllocateMemory' "$log" 2>/dev/null | tail -1 | grep -ao 'VK_[A-Z_]*' | head -1)
    [ -n "$PROBE_ALLOC" ] || PROBE_ALLOC=died
    PROBE_RC=$rc
    PROBE_MODE=$mode
    {
        printf '  %-14s chain %-8s option %-3s type %-2s -> %-36s (probe exit %s)\n' \
            "$tag" "$mode" "$option" "$type" "$PROBE_ALLOC" "$rc"
        grep -a 'DD_PLACED blob\|DISABLE_ADDRESS_CAPTURE_REPLAY is set' "$log" "$out/probe-$tag.capture.log" 2>/dev/null |
            sed 's/^/      /' | head -3
    } | tee -a "$summary"
}

# The version test, exercised against logs that already exist instead of only on a run that takes two
# minutes of game - round 120's lesson about an instrument that is never used on its own. Round 138's
# logs are the ones that failed it: cap262's log holds Proton's v3.1.1 line and the game's v2.6.2 line,
# and cap311's holds 3.1.1 only.
vcheck_mode() {
    local base
    base=${1:-$cbt/r138/out/20261212-043412}
    local rows bad=0 name log want expect got
    rows="cap262:$base/cap262.proton.log:2.6.2:match cap262-ask311:$base/cap262.proton.log:3.1.1:match cap311:$base/cap311.proton.log:3.1.1:match cap311-ask262:$base/cap311.proton.log:2.6.2:no cap311-ask310:$base/cap311.proton.log:3.1.0:no cap262-ask263:$base/cap262.proton.log:2.6.3:no"
    {
        printf '%-18s %-8s %-9s %-5s %s\n' log asking expected got "the log's DXVK lines"
        for row in $rows; do
            name=${row%%:*}; row=${row#*:}
            log=${row%%:*}; row=${row#*:}
            want=${row%%:*}; expect=${row##*:}
            if [ ! -f "$log" ]; then
                printf '%-18s %-8s %-9s %-5s %s\n' "$name" "$want" "$expect" "SKIP" "no $log"
                continue
            fi
            if version_check "$log" "$want"; then got=match; else got=no; fi
            if [ "$got" = "$expect" ]; then
                printf '%-18s %-8s %-9s %-5s %s\n' "$name" "$want" "$expect" "$got" "$(dxvk_lines "$log" | tr '\n' ' ')"
            else
                printf '%-18s %-8s %-9s %-5s %s   FAIL\n' "$name" "$want" "$expect" "$got" "$(dxvk_lines "$log" | tr '\n' ' ')"
                bad=1
            fi
        done
    } >"$out/vcheck.txt" 2>&1
    sed 's/^/    /' "$out/vcheck.txt" | tee -a "$summary"
    if [ "$bad" = 0 ]; then
        result vcheck "PASS - the version test accepts every log that holds the placed version and refuses the ones that do not (round 138's cap262 is no longer a MISMATCH)"
    else
        result vcheck "FAIL - the version test answers wrongly for at least one log (see vcheck.txt)"
    fi
}

probe_mode() {
    [ -n "${XDESX_GPU_DIR:-}" ] || { result probe "STOP - no vendor session"; return 0; }
    probe_build || { result probe "STOP - the probe did not build"; return 0; }
    log "--- probe: the allocation the capture layer adds to vkAllocateMemory (no game, no owner)"
    probe_one placed  placed  "$probe_type" off;   local base=$PROBE_ALLOC
    probe_one capoff  capture "$probe_type" off;   local broke=$PROBE_ALLOC
    probe_one capon   capture "$probe_type" on;    local fixed=$PROBE_ALLOC
    probe_one capon1  capture 1             on;    local fixed1=$PROBE_ALLOC
    local bad=0
    [ "$base"   = VK_SUCCESS ] || bad=1
    [ "$broke"  = VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS ] || [ "$broke" = died ] || bad=1
    [ "$fixed"  = VK_SUCCESS ] || bad=1
    [ "$fixed1" = VK_SUCCESS ] || bad=1
    {
        echo "=== round 142: vkAllocateMemory with the flags each chain produces"
        echo "  placed     $base    the placed layer's blob import, no capture layer, no option"
        echo "  capture    $broke   the capture layer adds DEVICE_ADDRESS_CAPTURE_REPLAY (round 138's cap311)"
        echo "  +option    $fixed   GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY=1 with the same chain"
        echo "  +type 1    $fixed1  the same on the device-local blob type"
    } | tee -a "$summary"
    # The probe's own capture is the proof that the allocation now reaches the file: round 138's cap311
    # had a 0-frame, 0-allocation capture because the call never returned.
    local f=$cap/probe-capon.gfxr
    if [ -s "$f" ]; then
        gf_info "$f" probe-capon
        echo "  allocations   $(sed -n 's/^[[:space:]]*Total allocations: *//p' "$out/probe-capon.info.txt" | head -1) in the probe's own capture" | tee -a "$summary"
    fi
    if [ "$bad" = 0 ]; then
        result probe "REPRODUCED and FIXED - the blob memory type answers $broke under the capture layer and $fixed with $replay_addr_off; the stack itself answers $base"
    else
        result probe "UNEXPECTED - placed $base, capture without the option $broke, with it $fixed, on type 1 $fixed1 (see $out/probe-*.log)"
    fi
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

# The environment a capture step would hand Steam, both shapes, printed without starting anything - the
# only part of this round's change that can be read off without the game.
capenv_mode() {
    {
        echo "=== what a capture step hands Steam (round 142)"
        echo "--- cap311 (the fix)"
        cap_env cap311 | sed 's/^/  /'
        echo "--- cap311_off (the round 138 shape, for the A/B)"
        ( addr_off=; cap_env cap311_off ) | sed 's/^/  /'
        echo "--- the difference"
        diff <(cap_env cap311) <( addr_off=; cap_env cap311_off ) | sed 's/^/  /'
    } | tee -a "$summary"
    result capenv "$(cap_env cap311 | grep -c .) assignment(s) with the fix, $( ( addr_off=; cap_env cap311_off ) | grep -c .) without; the difference is the one line above"
}

facts_gfxr() {
    local opt_count
    opt_count=$(grep -ac 'GFXRECON_DISABLE_ADDRESS_CAPTURE_REPLAY' "$gf_layer/libVkLayer_gfxreconstruct.so" 2>/dev/null || true)
    : "${opt_count:=0}"
    {
        echo
        echo "=== round 142: GFXReconstruct, placed above the wsi layer, capture-replay addresses off"
        echo "  tools         $gf_bin ($(gf_version))"
        echo "  layer         $gf_layer/libVkLayer_gfxreconstruct.so ($(sha256 "$gf_layer/libVkLayer_gfxreconstruct.so" | cut -c1-16)), manifest present: $([ -f "$gf_layer/VkLayer_gfxreconstruct.json" ] && echo yes || echo no)"
        echo "  implicit      $implicit_dir ($([ -f "$implicit_dir/VkLayer_gfxreconstruct.json" ] && echo present || echo 'written by each capture step'))"
        echo "  wsi layer     ${XDESX_GPU_DIR:-<no vendor session>}/libVkLayer_window_system_integration.so ($(sha256 "${XDESX_GPU_DIR:-/nonexistent}/libVkLayer_window_system_integration.so" 2>/dev/null | cut -c1-16))"
        echo "  placed        ${XDESX_GPU_DIR:-<no vendor session>}/placed/libxdesx-wine-placed.so ($(sha256 "${XDESX_GPU_DIR:-/nonexistent}/placed/libxdesx-wine-placed.so" 2>/dev/null | cut -c1-16))"
        echo "  option        $replay_addr_off (every capture step; the round 142 build of the layer reads it)"
        echo "  option count  ${opt_count} occurrence(s) of the option's name in the staged layer: $([ "$opt_count" -gt 0 ] && echo 'the round 142 build' || echo 'STOP - not the round 142 build, the option cannot work')"
        echo "  probe         $probe_bin $([ -x "$probe_bin" ] && echo present || echo 'built by probe')"
        echo "  test client   $tiny_bin $([ -x "$tiny_bin" ] && echo present || echo 'built by tiny')"
        echo "  captures      $(ls -l "$cap"/*.gfxr 2>/dev/null | awk '{printf "%s (%s bytes) ", $9, $5}')"
        echo "  capture extra ${cap_extra:-<none>}"
        echo "  control frames $cap262_frames (the layer closes the file there)"
        echo "  game wait     ${GAME_WAIT}s for cap311, ${GAME_WAIT_262:-90}s for cap262"
    } | tee -a "$summary"
}

mkdir -p "$out" "$cap" || exit 1
: >"$summary"

vendor_session || { echo "not a vendor session - switch to the Qualcomm driver first" >&2; exit 1; }

case "${1:-all}" in
    ll)     ll_mode; facts_gfxr ;;
    facts)  facts; facts_gfxr ;;
    chain)  chain_mode ;;
    probe)  probe_mode ;;
    capenv) capenv_mode ;;
    vcheck) vcheck_mode "${2:-}" ;;
    cap311) need_display cap311 && build_paint && cap311 ;;
    cap311_off) need_display cap311_off && build_paint && cap311_off ;;
    cap262) need_display cap262 && build_paint && cap262 ;;
    all)
        # Everything that needs no display first: a run in the wrong terminal still produces the
        # diagnosis (and says why it stopped) instead of nothing.
        facts
        facts_gfxr
        chain_mode
        probe_mode
        vcheck_mode
        need_display all && build_paint || exit 1
        cap311
        cap311_off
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
