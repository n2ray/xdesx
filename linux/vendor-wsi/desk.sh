#!/bin/bash
# Round 120 - what actually stops DXVK 2.7+, and where DXVK 3.x's device loss comes from.
#
# Round 116's ladder stopped at "the first version that does not survive". The phone said 2.7 already
# failed, and 2.7's own log says why: DXVK 2.7 turned its feature list into a hard adapter filter and
# requires VK_KHR_pipeline_library, which this driver does not advertise (neither it nor
# VK_EXT_graphics_pipeline_library). The device is found, then "Skipping: Device does not support
# required feature 'khrPipelineLibrary'", then "No adapters found" - no device at all, so no shaders, so
# nothing to dump, and Unity dereferences the failed factory (dxgi.dll, read at 0x10).
#
# That is a different failure from the one this stream is chasing: Proton's DXVK 3.1.1 creates a device,
# renders the title screen and loses the device ~20 s in. 3.0 relaxed the pipeline-library requirement
# back to optional (source: ENABLE_EXT(khrPipelineLibrary, true) in v2.7, false in v3.0/v3.1.1), so the
# official 3.x releases are the rungs that can answer the device-loss question - and round 116 never ran
# them because 2.7's no-adapter crash ended the ladder.
#
# So this desk classifies every rung instead of stopping at the first failure, and only a real
# VK_ERROR_DEVICE_LOST ends the walk:
#
#   ALIVE    no device loss, a picture
#   LOST     VK_ERROR_DEVICE_LOST (the axis this stream is about)
#   NODEV    no adapter at all - DXVK refused the device, and the log names the requirement it missed
#   DEAD     a device was attempted and refused (InitializeEngineGraphics failed)
#   EXITED   the process ended early with no loss and no picture (what 2.7's dxgi crash looks like)
#   MISMATCH the staged DLL did not load - the step measured nothing
#
#   ll              the staged versions and what the game directory holds now
#   facts           session, driver, staged versions with hashes, Proton's DXVK, screen, GPL support
#   d2_6_2          official DXVK 2.6.2 staged by this script: the staging proof and the control
#   ladder          2.7 -> 3.2.1, every rung, no stopping: the classification table at the end
#   d2_7 .. d3_2_1  one rung by name
#   dbg_<v>         that version with DXVK_LOG_LEVEL=debug and VK_LOADER_DEBUG=error: the ordered
#                   requirement walk (NODEV) or the last 200 lines before the loss (LOST)
#   spv_<v>         that version with DXVK_SHADER_DUMP_PATH: .spv and .dxbc it wrote, and the count
#   ctrl262         the game's own DLLs back (DXVK 2.6.2) - must be ALIVE
#   all             facts, verify, the probe's four shapes, then the switch scan, then ctrl262
#                   (~20 min: 8 min of probe at 120 s per shape, one game launch per switch)
#
# Round 125 added the last three: `verify` reads what the layer answers for its own presentation extensions under
# each XDESK_WSI_HIDE_EXT switch (no display, seconds), `probe` runs the same presents the game makes directly
# against the layer, with and without each extension (needs the desktop), and `w_scan` puts Proton's DXVK 3.1.1 in
# the game directory and repeats one group at a time - the control first, then present_wait, present_wait2,
# swapchain_maintenance1 and present_timing (a control: DXVK does not use it), stopping at the first ALIVE.
#
# How a step is judged, from DXVK's own log after the run rather than from the live file (Wine's stdout
# is block-buffered, which is why round 115 reported "no swapchain" for runs that had one): the device
# loss count, whether DXVK found an adapter at all, which requirement it named when it did not, the
# swapchain's buffer size, the DXVK version string that actually loaded - and, independently, the paint
# probe's non-black share of the game's own window.
#
# The two DLLs that are in the game directory when the run starts are moved to $root/orig and put back by
# the ctrl262 step and again by the trap (EXIT INT TERM HUP). Nothing else in the game directory is
# touched, and no step writes outside $root, Steam's log, Steam itself and those two DLLs.
set -u

root=${ROOT:-$(cd -- "$(dirname -- "$0")" && pwd)}
out_root=${OUT:-$root/out}
stamp=$(date +%Y%m%d-%H%M%S)
out=$out_root/$stamp
summary=$out/summary.txt
steam_dir=${STEAM_DIR:-$HOME/.local/share/Steam}
steam_launcher=${XDESX_STEAM:-$HOME/.local/bin/xdesx-steam}
proton="$steam_dir/compatibilitytools.d/DroidDeck-Proton 11-14.2"
game_dir=${GAME_DIR:-$steam_dir/steamapps/common/Townscaper}
game_id=1291340
proton_log=$HOME/steam-$game_id.log
compatdata=$steam_dir/steamapps/compatdata/$game_id
player_log="$compatdata/pfx/drive_c/users/steamuser/AppData/LocalLow/Raw Fury/Townscaper/Player.log"
game_wait=${GAME_WAIT:-50}
paint_src=${PAINT_C:-$root/paint.c}
paint_bin=$root/paint
versions_file=$root/versions.txt

# Round 125: the layer's own presentation extensions. The test build of the layer and the probe that measures it
# sit beside this script (their sources are linux/vendor-wsi/probes and window-system-integration.patch), and the
# layer directory is process-local: VK_IMPLICIT_LAYER_PATH replaces the loader's implicit search path,
# VK_DRIVER_FILES names the copy of vendor.json beside it - which is what the layer manifest's enable_environment
# matches - and XDESK_GPU_PROBE=1 keeps xdesx-gpu-env from touching the ld cache and the global symlink. The
# installed bundle and any running session stay as they are.
layers_dir=${LAYERS:-$root/layers}
probe_bin=${PROBE:-$root/present-probe}
probe_seconds=${PROBE_SECONDS:-120}
ladder_file=$out/ladder.txt

# The versions in release order. 2.6.2 is the game's own DLLs and the control; 3.0 is the new compiler;
# 3.2.1 is newer than Proton's 3.1.1, so it also answers "did upstream fix the loss".
ladder_all="2.6.2 2.7 2.7.1 3.0 3.0.1 3.0.2 3.1 3.1.1 3.2 3.2.1"

# The DLLs the owner approved this run against: what the game directory held when the round started.
orig_d3d11=858d1a848dd5023191cb16cd986e0f00008faf5df8a87b5c835b56cf4b646910
orig_dxgi=67d7ca4a4f8f66baabd381c73b52a8e85870083e868ed474a4bc58b7da486883

log() { printf '%s %s\n' "$(date +%H:%M:%S)" "$*" | tee -a "$summary"; }
result() { printf 'RESULT %-10s %s\n' "$1" "$2" | tee -a "$summary"; }

ran_game=0
took=0
LAST_LOST=0
LAST_DEAD=0
steam_env_key=
step=
WANT_VERSION=
SVERDICT=
# Set by v_switch for the step it is about to run: a step whose switch never reached the game measured nothing.
switch_token=

sha256() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }

stop_game() {
    pkill -f '[T]ownscaper.exe' 2>/dev/null || return 0
    local i
    for i in $(seq 1 10); do pgrep -f '[T]ownscaper.exe' >/dev/null || return 0; sleep 1; done
    pkill -9 -f '[T]ownscaper.exe' 2>/dev/null
    sleep 1
}

# The trap must not print: run.log's last line is the script's own "done".
restore_orig() {
    [ "$took" = 1 ] || return 0
    local f
    for f in d3d11.dll dxgi.dll; do
        [ -f "$root/orig/$f" ] || continue
        cp -f "$root/orig/$f" "$game_dir/$f" || return 1
    done
    took=0
    return 0
}

on_exit() {
    local rc=$?
    [ "$ran_game" = 1 ] && stop_game
    if [ "$took" = 1 ]; then
        if restore_orig; then printf 'the game directory holds its own DLLs again\n' >>"$out/trap.txt"
        else printf 'STOP: could not put the original DLLs back, they are in %s/orig\n' "$root" >>"$out/trap.txt"; fi
    fi
    return $rc
}
trap on_exit EXIT INT TERM HUP

# The DLLs the owner's exception is about: they go aside for the whole run and come back at the end. If
# they are not the two files the brief pins, this script stops without touching the game directory.
take_orig() {
    [ "$took" = 1 ] && return 0
    local f h want
    mkdir -p "$root/orig" || return 1
    for f in d3d11.dll dxgi.dll; do
        if [ ! -f "$game_dir/$f" ]; then
            log "STOP: no $f in $game_dir - the game is not in the state this run expects, nothing was touched"
            return 1
        fi
        want=$orig_d3d11
        [ "$f" = dxgi.dll ] && want=$orig_dxgi
        h=$(sha256 "$game_dir/$f")
        if [ "$h" != "$want" ]; then
            log "STOP: $f is $h, not the DXVK 2.6.2 the brief pins ($want) - nothing was touched"
            return 1
        fi
    done
    for f in d3d11.dll dxgi.dll; do
        mv -f "$game_dir/$f" "$root/orig/$f" || { log "STOP: cannot move $f aside"; return 1; }
    done
    took=1
    log "    the game's own DLLs are in $root/orig (DXVK 2.6.2, both hashes checked)"
    return 0
}

# One version into the game directory. The copy is hashed against the staged file, so "which DXVK ran"
# is answered by the file that was placed, and later by DXVK's own version line.
place_version() {
    local v=$1 f h want
    [ -d "$root/dxvk-$v" ] || { log "STOP: no $root/dxvk-$v - stage the releases with dxvk-releases.sh"; return 1; }
    for f in d3d11.dll dxgi.dll; do
        [ -f "$root/dxvk-$v/$f" ] || { log "STOP: $root/dxvk-$v/$f is missing"; return 1; }
        cp -f "$root/dxvk-$v/$f" "$game_dir/$f" || { log "STOP: cannot copy $f into the game directory"; return 1; }
        h=$(sha256 "$game_dir/$f")
        want=$(sha256 "$root/dxvk-$v/$f")
        [ "$h" = "$want" ] || { log "STOP: $game_dir/$f hashed $h, the staged file $want"; return 1; }
    done
    log "    game directory: DXVK $v ($(sha256 "$game_dir/d3d11.dll" | cut -c1-16) / $(sha256 "$game_dir/dxgi.dll" | cut -c1-16))"
    return 0
}

vendor_session() {
    if [ -z "${XDESX_GPU_DIR:-}" ] && [ -r /usr/local/bin/xdesx-gpu-env ]; then
        # shellcheck disable=SC1091
        . /usr/local/bin/xdesx-gpu-env || return 1
    fi
    # The session exports the bundle directory under the name its APK knows (XDESK_GPU_DIR after the rename,
    # XDESX_GPU_DIR before it); everything below uses one name.
    : "${XDESX_GPU_DIR:=${XDESK_GPU_DIR:-}}"
    [ -n "${XDESX_GPU_DIR:-}" ]
}

build_paint() {
    [ -f "$paint_src" ] || { log "STOP: no $paint_src"; return 1; }
    if [ -x "$paint_bin" ] && [ "$paint_bin" -nt "$paint_src" ]; then return 0; fi
    log "building the paint probe"
    gcc -O2 -Wall -Wextra -std=gnu11 -o "$paint_bin" "$paint_src" -lX11 >>"$out/build.txt" 2>&1 ||
        { log "STOP: paint did not build, see $out/build.txt"; return 1; }
}

ll() {
    local v f
    {
        echo "=== staged versions (dxvk-releases.sh wrote $versions_file)"
        if [ -f "$versions_file" ]; then sed 's/^/  /' "$versions_file"; else echo "  none - run dxvk-releases.sh"; fi
        echo
        echo "=== what is on disk now"
        for v in $ladder_all; do
            for f in d3d11.dll dxgi.dll; do
                if [ -f "$root/dxvk-$v/$f" ]; then
                    printf '  %-7s %-10s %8s %s\n' "$v" "$f" "$(stat -c %s "$root/dxvk-$v/$f")" "$(sha256 "$root/dxvk-$v/$f" | cut -c1-16)"
                fi
            done
        done
        echo
        echo "=== the game directory"
        for f in d3d11.dll dxgi.dll; do
            if [ -f "$game_dir/$f" ]; then
                printf '  %-10s %8s %s\n' "$f" "$(stat -c %s "$game_dir/$f")" "$(sha256 "$game_dir/$f" | cut -c1-16)"
            else
                printf '  %-10s absent\n' "$f"
            fi
        done
        echo "  (858d1a84.../67d7ca4a... = DXVK 2.6.2, the pair this run must leave behind)"
    } >"$out/ll.txt" 2>&1
    sed 's/^/    /' "$out/ll.txt" | tee -a "$summary"
    result ll "$out/ll.txt"
}

# What the driver offers, measured in this session: the two graphics-pipeline-library extensions are the
# ones DXVK 2.7 made a requirement (round 120). vulkaninfo is the guest's own client, so no probe binary
# and no headers are needed here.
gpl_facts() {
    local names
    if ! command -v vulkaninfo >/dev/null 2>&1; then echo "  vulkaninfo not installed - not measured"; return 0; fi
    names=$(timeout 60 vulkaninfo 2>/dev/null | grep -aoE 'VK_(KHR|EXT)_(graphics_)?pipeline_library' | sort -u)
    if [ -n "$names" ]; then printf '  icd offers: %s\n' "$(echo "$names" | tr '\n' ' ')"
    else echo "  icd offers neither VK_KHR_pipeline_library nor VK_EXT_graphics_pipeline_library"; fi
}

facts() {
    {
        echo "date          $(date)"
        echo "host          $(uname -srm)"
        echo "session       DISPLAY=${DISPLAY:-unset} XDESX_VENDOR_VULKAN=${XDESX_VENDOR_VULKAN:-unset}"
        echo "bundle        $(cat /usr/local/bin/xdesx-gpu.id 2>/dev/null)"
        echo "gpu dir       ${XDESX_GPU_DIR:-unset}"
        echo "icd           ${VK_DRIVER_FILES:-unset}"
        echo "screen        $(xdpyinfo 2>/dev/null | sed -n 's/^  dimensions: *\([0-9]*x[0-9]*\).*/\1/p' | head -1)"
        echo "proton        $(cat "$proton/files/lib/wine/dxvk/version" 2>/dev/null)"
        echo "proton dll    $(sha256 "$proton/files/lib/wine/dxvk/i386-windows/d3d11.dll" | cut -c1-16)"
        echo
        echo "=== graphics pipeline library, the requirement DXVK 2.7 added"
        gpl_facts
        echo
        echo "=== the staged releases this ladder needs (dxvk-releases.sh stages them; desk only places them)"
        if [ -f "$versions_file" ]; then sed 's/^/  /' "$versions_file"; else echo "  $versions_file is missing"; fi
        echo
        echo "=== the game directory, as this run found it"
        for f in d3d11.dll dxgi.dll; do
            if [ -f "$game_dir/$f" ]; then
                printf '  %-10s %s  (2.6.2 is %s)\n' "$f" "$(sha256 "$game_dir/$f")" "$([ "$f" = d3d11.dll ] && echo "${orig_d3d11:0:16}..." || echo "${orig_dxgi:0:16}...")"
            else
                printf '  %-10s absent\n' "$f"
            fi
        done
        echo
        echo "=== round 125: the layer's own presentation extensions"
        echo "  test layer  $layers_dir/libVkLayer_window_system_integration.so ($(sha256 "$layers_dir/libVkLayer_window_system_integration.so" 2>/dev/null | cut -c1-16))"
        echo "  installed   ${XDESX_GPU_DIR:-<no vendor session>}/libVkLayer_window_system_integration.so ($(sha256 "${XDESX_GPU_DIR:-/nonexistent}/libVkLayer_window_system_integration.so" 2>/dev/null | cut -c1-16))"
        echo "  probe       $probe_bin ($(sha256 "$probe_bin" 2>/dev/null | cut -c1-16)), $probe_seconds s per shape"
        echo "  switch      ${XDESK_WSI_HIDE_EXT:-<unset>} (this shell; each step sets its own)"
    } >"$out/facts.txt" 2>&1
    sed 's/^/    /' "$out/facts.txt" | tee -a "$summary"
    result facts "$out/facts.txt"
}

# Steam hands its environment to Proton and to the game, so an environment variant needs the client
# restarted; a version step only changes files in the game directory and does not.
start_steam() {
    local key="$*"
    if pgrep -x steam >/dev/null 2>&1; then
        if [ "$key" = "$steam_env_key" ]; then return 0; fi
        pkill -x steam 2>/dev/null
        local i
        for i in $(seq 1 30); do pgrep -x steam >/dev/null 2>&1 || break; sleep 1; done
        if pgrep -x steam >/dev/null 2>&1; then log "    Steam did not exit"; return 1; fi
    fi
    [ -x "$steam_launcher" ] || { log "    no launcher at $steam_launcher"; return 1; }
    local log_level=info
    case " $* " in *DXVK_LOG_LEVEL=*) log_level='';; esac
    # setsid: the client must not die with this shell (round 115 lost a step that way).
    ( env -u DXVK_HUD PROTON_LOG=1 ${log_level:+DXVK_LOG_LEVEL=$log_level} XDESX_GPU_DIAGNOSTICS=1 "$@" \
          setsid nohup "$steam_launcher" >"$out/steam-${step:-steam}.log" 2>&1 & )
    local i
    for i in $(seq 1 60); do pgrep -f steamwebhelper >/dev/null 2>&1 && break; sleep 1; done
    sleep 15
    pgrep -x steam >/dev/null 2>&1 || { log "    Steam is not up"; return 1; }
    steam_env_key=$key
    log "    Steam is up: PROTON_LOG=1 ${*:-no variant}"
}

# The game process itself, not the shell or the container that launched it.
game_pid() {
    local p
    for p in $(pgrep -f '[T]ownscaper.exe' 2>/dev/null); do
        [ "$(cat "/proc/$p/comm" 2>/dev/null)" = "Townscaper.exe" ] && { echo "$p"; return 0; }
    done
    return 1
}

# The verdict, from the numbers the log gave. Kept out of run_game so it can be run against a saved set of
# numbers instead of a 50-second game launch (a check that cannot be exercised is how round 115 got a test
# that was vacuously true). Sets VERDICT (the sentence) and SVERDICT (the code the ladder reads).
classify_step() {
    local loss=$1 noadapt=$2 dead=$3 died=$4 best=$5 samples=$6 factory=$7 skipped=$8
    local swap_size=$9 mism=${10} want_v=${11} dxvk_all=${12} best_at=${13}
    SVERDICT=OTHER
    LAST_LOST=0
    LAST_DEAD=0
    if [ "$mism" = 1 ]; then
        VERDICT="MISMATCH - DXVK $want_v was placed, the log says ${dxvk_all:-nothing}; this step measured nothing"
        SVERDICT=MISMATCH; LAST_DEAD=1
    elif [ "$loss" -gt 0 ]; then
        VERDICT="LOST - VK_ERROR_DEVICE_LOST, ${loss} failed submission(s), ${swap_size:-no} swapchain, best paint ${best}%"
        SVERDICT=LOST; LAST_LOST=1
    elif [ "$noadapt" -gt 0 ]; then
        VERDICT="NODEV - DXVK found the device and refused it: no adapter (${skipped:-no requirement named})"
        SVERDICT=NODEV
    elif [ "$dead" -gt 0 ]; then
        VERDICT="DEAD - the game could not create a device (InitializeEngineGraphics failed)"
        SVERDICT=DEAD; LAST_DEAD=1
    elif [ "${died:-0}" -gt 0 ] && [ "$best" = 0 ]; then
        if [ "$factory" -gt 0 ]; then
            VERDICT="EXITED - the game ended at ${died}s with no device loss and no picture (Unity: 'failed to create factory')"
        else
            VERDICT="EXITED - the game ended at ${died}s with no device loss and no picture"
        fi
        SVERDICT=EXITED
    elif [ "$samples" -gt 0 ] && awk -v a="$best" 'BEGIN{exit !(a>5)}'; then
        VERDICT="ALIVE - no device loss in ${game_wait}s, title screen painted (nonblack ${best}% at ${best_at}s)"
        SVERDICT=ALIVE
    else
        VERDICT="ALIVE - no device loss in ${game_wait}s, but the paint probe found no picture (${swap_size:-no} swapchain)"
        SVERDICT=ALIVE
    fi
}

run_game() {
    local step_name=$1 what=$2
    local start=0 pid=0 t=0 died='' last_sample=0 samples=0 best=0 best_at=0
    local line lit rss=0 rss_max=0

    rm -f "$proton_log"
    ( "$steam_launcher" -applaunch "$game_id" >"$out/applaunch-$step_name.txt" 2>&1 & )
    start=$SECONDS
    for t in $(seq 1 60); do pid=$(game_pid) && break; sleep 1; done
    if [ -z "${pid:-}" ]; then
        result "$step_name" "NO GAME - Townscaper.exe did not start (see $out/applaunch-$step_name.txt)"
        LAST_LOST=0
        LAST_DEAD=1
        SVERDICT=NOGAME
        return 0
    fi
    log "    the game is up after $((SECONDS - start)) s (pid $pid)"

    while [ $((SECONDS - start)) -lt "$game_wait" ]; do
        t=$((SECONDS - start))
        # The paint probe is the independent half of the verdict: is there a picture on the screen.
        if [ "$t" -ge 12 ] && [ $((t - last_sample)) -ge 5 ]; then
            last_sample=$t
            line=$(timeout 20 "$paint_bin" --pid "$pid" 2>/dev/null | head -1)
            lit=$(printf '%s' "$line" | sed -n 's/.*nonblack=\([0-9.]*\)%.*/\1/p')
            printf '%4ss %s\n' "$t" "$line" >>"$out/$step_name.paint.txt"
            case "${lit:-}" in
                ''|*[!0-9.]*) ;;
                *) samples=$((samples + 1))
                   if awk -v a="$lit" -v b="$best" 'BEGIN{exit !(a>b)}'; then best=$lit; best_at=$t; fi ;;
            esac
        fi
        rss=$(awk '/^VmRSS:/ {print $2}' "/proc/$pid/status" 2>/dev/null)
        case "${rss:-}" in ''|*[!0-9]*) ;; *) [ "$rss" -gt "$rss_max" ] && rss_max=$rss ;; esac
        pgrep -f '[T]ownscaper.exe' >/dev/null || { died=$((SECONDS - start)); break; }
        sleep 1
    done

    stop_game
    sleep 2
    log "    the game is ended"

    local loss=0 dead=0 noadapt=0 skipped='' swap_size='' dxvk='' dxvk_all='' mism=0
    local factory=0 placed=0
    if [ -f "$proton_log" ]; then
        grep -avE '^[0-9.]+:[0-9a-f]+:[0-9a-f]+:trace:' "$proton_log" |
            grep -avE '^context_flags |^(err|warn):threadname' | tail -c 8000000 >"$out/$step_name.proton.log"
        cp "$player_log" "$out/$step_name.Player.log" 2>/dev/null
        loss=$(grep -ac 'VK_ERROR_DEVICE_LOST' "$out/$step_name.proton.log")
        dead=$(grep -ac 'InitializeEngineGraphics failed' "$out/$step_name.proton.log")
        noadapt=$(grep -ac 'No adapters found' "$out/$step_name.proton.log")
        skipped=$(grep -a "Skipping: Device does not support required feature" "$out/$step_name.proton.log" |
                  sed "s/.*required feature '\([^']*\)'.*/\1/" | sort -u | head -3 | tr '\n' ' ')
        placed=$(grep -ac 'DD_PLACED device active' "$out/$step_name.proton.log")
        # Unity's own words when DXVK handed it no factory; the dxgi crash of round 120 follows this line.
        factory=$(grep -ac 'failed to create factory' "$out/$step_name.Player.log" 2>/dev/null)
        swap_size=$(grep -ao 'Buffer size: *[0-9]*x[0-9]*' "$out/$step_name.proton.log" | sed 's/.*: *//' | head -1)
        # Both DXVK devices a Proton prefix creates print their version; a game-local DLL pair shows up as
        # one of them, Proton's own DXVK for the Media Foundation device as the other.
        dxvk_all=$(grep -a 'DXVK: v' "$out/$step_name.proton.log" | sed 's/.*DXVK: //' | sort -u)
        dxvk=$(printf '%s\n' "$dxvk_all" | head -1)
        rm -f "$proton_log"
    fi
    {
        echo "=== $step_name: $what"
        echo "dxvk loaded    $(printf '%s' "${dxvk_all:-<no line>}" | tr '\n' ' ')"
        echo "adapters       $([ "$noadapt" -gt 0 ] && echo 'none - DXVK refused the device' || echo 'found')"
        echo "missed req     ${skipped:-<none named>}"
        echo "device lost    ${loss} occurrence(s) of VK_ERROR_DEVICE_LOST"
        echo "device create  ${dead} occurrence(s) of InitializeEngineGraphics failed"
        echo "factory        ${factory} 'failed to create factory' line(s) in Player.log"
        echo "placed layer   ${placed} 'DD_PLACED device active' line(s)"
        echo "swapchain      ${swap_size:-<none>}"
        echo "exit           ${died:+t=${died}s}"
        echo "paint          best nonblack ${best:-0}% at ${best_at}s over ${samples} sample(s)"
        echo "peak VmRSS     ${rss_max} kB"
        echo "=== the driver's own errors"
        grep -aE 'VK_ERROR|err:   (Dxvk|D3D11)|No adapters found|Skipping: Device does not' "$out/$step_name.proton.log" 2>/dev/null |
            sort | uniq -c | sort -rn | head -12
        echo "=== adapter selection"
        grep -aE 'Found device:|Skipping: Device does not|No adapters found|Failed to create a Vulkan instance|Enabled instance extensions' "$out/$step_name.proton.log" 2>/dev/null | head -12
        echo "=== the two requirements DXVK 2.7 made hard, as this log reports them"
        grep -aE -A1 'VK_KHR_pipeline_library:|VK_EXT_graphics_pipeline_library:|VK_KHR_maintenance5:' "$out/$step_name.proton.log" 2>/dev/null | head -12
        echo "=== the placed layer"
        grep -a 'DD_PLACED device active' "$out/$step_name.proton.log" 2>/dev/null | head -2
        grep -aoE 'DD_PLACED blob size=[0-9]+ type=[0-9]+ host=[01]' "$out/$step_name.proton.log" 2>/dev/null |
            sed 's/DD_PLACED blob size=[0-9]* //' | sort | uniq -c | sort -rn | head -6
        echo "=== the layer switch (round 125)"
        echo "layer line     $(grep -ac 'xdesx-wsi: XDESK_WSI_HIDE_EXT' "$out/$step_name.proton.log" 2>/dev/null || true) occurrence(s) of the switch's own line in this process tree"
        grep -a 'xdesx-wsi: XDESK_WSI_HIDE_EXT' "$out/$step_name.proton.log" 2>/dev/null | head -1
        echo "client enabled (from DXVK's own list; nothing = the client did not enable any of them)"
        grep -aA24 'Enabled device extensions' "$out/$step_name.proton.log" 2>/dev/null |
            grep -aE 'VK_KHR_present|swapchain_maintenance1|VK_EXT_present_timing' | head -8
        echo "=== the swapchain and the version"
        grep -aE 'DXVK: v|Presenter: Actual swapchain|Buffer size:|Image count:|Present mode:' "$out/$step_name.proton.log" 2>/dev/null | head -8
        if [ "${loss:-0}" -gt 0 ]; then
            local at
            at=$(grep -an -m1 'VK_ERROR_DEVICE_LOST' "$out/$step_name.proton.log" | cut -d: -f1)
            echo "=== the 40 lines before the first device loss (line ${at:-?})"
            [ -n "${at:-}" ] && sed -n "$(( at > 40 ? at - 40 : 1 )),${at}p" "$out/$step_name.proton.log" 2>/dev/null | head -45
        fi
        echo "=== Unity's last line"
        tail -2 "$out/$step_name.Player.log" 2>/dev/null | tr -s ' \r' ' ' | head -2
    } >>"$out/$step_name.txt" 2>&1

    # The version that ran has to be the version that was placed, or the step measured nothing. A release
    # build prints its tag exactly; a fork (Proton's, "-235-g<hash>-GE-Proton") does not, which is how a
    # DLL override that did not take shows up.
    local want_v=$WANT_VERSION
    if [ -n "$want_v" ] && [ -n "$dxvk_all" ]; then
        printf '%s\n' "$dxvk_all" | grep -qx "v$want_v" || mism=1
    fi

    classify_step "$loss" "$noadapt" "$dead" "${died:-0}" "$best" "$samples" "$factory" \
                  "$skipped" "$swap_size" "$mism" "$want_v" "${dxvk_all:-}" "$best_at"
    # A switch step whose own stderr line is not in the log did not reach the game - the layer inside Steam's
    # container is a different process tree, so this is the only way to know the step measured the switch at all.
    if [ -n "${switch_token:-}" ]; then
        local hits
        hits=$(grep -ac 'xdesx-wsi: XDESK_WSI_HIDE_EXT' "$out/$step_name.proton.log" 2>/dev/null || true)
        if [ "${hits:-0}" -eq 0 ]; then
            SVERDICT=NOTREACHED
            VERDICT="NOT REACHED - XDESK_WSI_HIDE_EXT=$switch_token has no line in the game's log, so the test layer never loaded there; this step measured nothing"
        fi
    fi
    log "    dxvk ${dxvk:-?}, loss ${loss}, adapters $([ "$noadapt" -gt 0 ] && echo none || echo found), swapchain ${swap_size:-none}, paint ${best}%"
    result "$step_name" "$VERDICT"
    return 0
}

step=
run_step() {
    step=$1
    local what=$2
    shift 2
    stop_game
    ran_game=1
    log "--- $step: $what"
    start_steam "$@" || { result "$step" "NO STEAM - the variant could not start"; LAST_LOST=0; LAST_DEAD=1; SVERDICT=NOSTEAM; return 0; }
    run_game "$step" "$what"
}

# One version, by name, with the version its log must show. The verdict is appended to $ladder_file so the
# ladder can be read back as a table instead of inferring it from RESULT lines.
v_version() {
    local v=$1 name=${1//./_}
    WANT_VERSION=$v
    place_version "$v" || { result "d$name" "STOP - $v is not staged"; LAST_LOST=0; LAST_DEAD=1; SVERDICT=STOP; return 0; }
    run_step "d$name" "official DXVK $v in the game directory"
    printf '%s %s\n' "$v" "$SVERDICT" >>"$ladder_file"
}

# Every rung, in order, and nothing stops the walk: a version that cannot get an adapter is not a version
# that lost the device, and the rung that answers the stream's question (3.x) is above it.
v_ladder() {
    local v first_lost='' nod
    for v in $ladder_all; do
        [ "$v" = 2.6.2 ] && continue
        v_version "$v"
    done
    first_lost=$(awk '$2=="LOST"{print $1; exit}' "$ladder_file")
    nod=$(awk '$2=="NODEV"{printf "%s ", $1}' "$ladder_file")
    {
        echo "=== every rung, in order (from $ladder_file)"
        sed 's/^/  /' "$ladder_file"
    } | tee -a "$summary"
    result ladder "no-adapter: ${nod:-none} | first device loss: ${first_lost:-none} | table above"
    NODEV_VERSIONS=${nod% }
    FIRST_LOST=$first_lost
}

v_k_lvl11() {
    local v=${1:-$FIRST_LOST}
    WANT_VERSION=$v
    place_version "$v" || { result k_lvl11 "STOP - $v is not staged"; return 0; }
    run_step k_lvl11 "DXVK $v + d3d11.maxFeatureLevel = 11_0" DXVK_CONFIG="d3d11.maxFeatureLevel = 11_0"
}

v_k_sincos() {
    local v=${1:-$FIRST_LOST}
    WANT_VERSION=$v
    place_version "$v" || { result k_sincos "STOP - $v is not staged"; return 0; }
    run_step k_sincos "DXVK $v + dxvk.lowerSinCos = True" DXVK_CONFIG="dxvk.lowerSinCos = True"
}

v_k_srs() {
    local v=${1:-$FIRST_LOST}
    WANT_VERSION=$v
    place_version "$v" || { result k_srs "STOP - $v is not staged"; return 0; }
    run_step k_srs "DXVK $v + d3d11.forceSampleRateShading = True" DXVK_CONFIG="d3d11.forceSampleRateShading = True"
}

# Round 123: the only 3.x settings that touch the descriptor model. Both are Tristate and only pick
# between VK_EXT_descriptor_heap, VK_EXT_descriptor_buffer and the legacy sampler heap
# (dxvk_options.cpp, dxvk_sampler.cpp); this driver has neither extension, so "Disabled" is the state
# DXVK is already in and the step is the proof that no config key can take the sampler heap away.
v_k_desc() {
    local v=${1:-$FIRST_LOST}
    WANT_VERSION=$v
    place_version "$v" || { result k_desc "STOP - $v is not staged"; return 0; }
    run_step k_desc "DXVK $v + descriptor heap/buffer disabled (the only descriptor keys 3.x has)" \
        DXVK_CONFIG="dxvk.enableDescriptorHeap = Disabled, dxvk.enableDescriptorBuffer = Disabled"
}

# DXVK's own requirement walk (NODEV) or its last 200 lines before the loss (LOST). Both variants share
# one environment, so the runner restarts Steam once for the pair.
v_dbg() {
    local v=$1 name=${1//./_}
    [ -n "$v" ] || { result dbg "SKIP - no version to debug"; return 0; }
    WANT_VERSION=$v
    place_version "$v" || { result "dbg_$name" "STOP - $v is not staged"; return 0; }
    run_step "dbg_$name" "DXVK $v with DXVK_LOG_LEVEL=debug VK_LOADER_DEBUG=error" \
        DXVK_LOG_LEVEL=debug VK_LOADER_DEBUG=error
    {
        echo "=== $v: the requirement walk and the loader's own errors"
        grep -aE 'Skipping:|No adapters found|Found device|loader_|ERROR|error:' "$out/dbg_$name.proton.log" 2>/dev/null | head -40
        echo
        echo "=== the last 200 lines DXVK wrote before the end"
        tail -200 "$out/dbg_$name.proton.log" 2>/dev/null
    } >"$out/dbg_$name.tail.txt" 2>&1
    result "dbg_$name" "kept $out/dbg_$name.tail.txt ($(stat -c %s "$out/dbg_$name.tail.txt" 2>/dev/null) bytes)"
}

# The SPIR-V DXVK generates, for one version. Two things round 116 got wrong: a dump of 2.7 has nothing to
# write (no device, so no shaders), and a count of 0 cannot be told from a path DXVK could not open - so the
# control version is dumped first, in the same run, as the canary.
v_spv() {
    local v=$1 name=${1//./_}
    local dir=$root/dump/spv-$v
    [ -n "$v" ] || { result spv "SKIP - no version to dump"; return 0; }
    WANT_VERSION=$v
    place_version "$v" || { result "spv_$name" "STOP - $v is not staged"; return 0; }
    if [ -e "$dir" ]; then
        if [ -n "$(findmnt -R "$dir" 2>/dev/null)" ]; then
            result "spv_$name" "STOP - $dir contains a mount point, not deleting it"
            return 0
        fi
        rm -rf "$dir"
    fi
    mkdir -p "$dir" || { result "spv_$name" "STOP - cannot create $dir"; return 0; }
    # DXVK writes with str::topath(), which under Wine only converts to UTF-16 - a "/home/..." path is NOT
    # translated, and NT reads a leading separator as the current drive's root (C:\home\...). The prefix has
    # z: -> /, so the Windows spelling of the same directory is the one DXVK can open.
    local win="Z:${dir//\//\\}"
    run_step "spv_$name" "DXVK $v with DXVK_SHADER_DUMP_PATH=$win" DXVK_SHADER_DUMP_PATH="$win"
    local spv dxbc
    spv=$(find "$dir" -name '*.spv' 2>/dev/null | wc -l)
    dxbc=$(find "$dir" -name '*.dxbc' 2>/dev/null | wc -l)
    {
        echo "=== the dump"
        echo "  .spv  $spv"
        echo "  .dxbc $dxbc"
        echo "  first names:"
        find "$dir" \( -name '*.spv' -o -name '*.dxbc' \) 2>/dev/null | head -6 | sed 's/^/    /'
    } >>"$out/spv_$name.txt" 2>&1
    if [ "$spv" = 0 ] && [ "$dxbc" = 0 ]; then
        case "$SVERDICT" in
            NODEV) result "spv_$name" "0 modules - expected: $v never created a device, so it compiled no shader" ;;
            *)     result "spv_$name" "0 modules with a device present - the dump path or the env did not reach DXVK" ;;
        esac
    else
        result "spv_$name" "$spv SPIR-V, $dxbc DXBC modules in $dir ($(du -sh "$dir" 2>/dev/null | cut -f1))"
    fi
}

v_ctrl262() {
    if ! restore_orig; then
        result ctrl262 "STOP - the game's own DLLs are not in $root/orig"
        return 0
    fi
    log "    the game's own DXVK is back in place"
    WANT_VERSION=2.6.2
    run_step ctrl262 "the game's own DXVK 2.6.2, the control that must be ALIVE"
    if [ "$LAST_LOST" = 1 ] || [ "$LAST_DEAD" = 1 ]; then
        result ctrl262 "HARNESS - the control did not run healthy; the ladder's verdicts are not comparable"
    fi
}

need_display() {
    [ -n "${DISPLAY:-}" ] && return 0
    result "$1" "NO DISPLAY - run this step in the desktop's own terminal (DISPLAY is unset here)"
    return 1
}

# Round 125: what the layer answers for its own presentation extensions, per switch, before any game runs. Same
# lesson as round 115 - an instrument that is only ever used on the run it is supposed to explain has not been
# exercised. No display needed: present-probe --features creates an instance and a device and prints the features.
v_verify() {
    local name=verify
    [ -x "$probe_bin" ] || { result $name "STOP - no probe at $probe_bin"; return 0; }
    [ -f "$layers_dir/xdesx-vendor-wsi.json" ] || { result $name "STOP - no test layer at $layers_dir"; return 0; }
    # token:presentId:presentWait:presentId2:presentWait2:swapchainMaintenance1:presentTiming
    local rows=" :1:1:1:1:1:1 present_wait:0:0:1:1:1:1 present_wait2:1:1:0:0:1:1
swapchain_maintenance1:1:1:1:1:0:1 present_timing:1:1:1:1:1:0 all:0:0:0:0:0:0"
    local row token want got text lines bad=0
    {
        printf '%-22s %-13s %-13s %s\n' "XDESK_WSI_HIDE_EXT" "want" "got" "the layer's own line"
        for row in $rows; do
            token=${row%%:*}
            want=${row#*:}
            text=$(env XDESK_GPU_PROBE=1 VK_IMPLICIT_LAYER_PATH="$layers_dir" \
                        VK_DRIVER_FILES="$layers_dir/vendor.json" XDESK_WSI_HIDE_EXT="$token" \
                        "$probe_bin" --features 2>&1)
            got=$(printf '%s\n' "$text" | sed -n 's/^feature  *//p' | head -1 |
                  awk '{ for (i = 1; i <= NF; i++) { n = split($i, a, "="); printf "%s%s", (i > 1 ? ":" : ""), a[n] } }')
            lines=$(printf '%s\n' "$text" | grep -c '^xdesx-wsi:' || true)
            if [ "$got" != "$want" ] || [ "$lines" -gt 1 ]; then
                bad=1
                printf '%-22s %-13s %-13s %s FAIL\n' "${token:-<none>}" "$want" "${got:-<none>}" "$lines"
            else
                printf '%-22s %-13s %-13s %s PASS\n' "${token:-<none>}" "$want" "${got:-<none>}" "$lines"
            fi
        done
    } >"$out/verify.txt" 2>&1
    sed 's/^/    /' "$out/verify.txt" | tee -a "$summary"
    if [ "$bad" = 0 ]; then
        result verify "PASS - each switch answers exactly its group as absent, and the layer says so"
    else
        result verify "FAIL - a switch does not answer what it says it hides (see verify.txt)"
    fi
}

# One present shape against the layer. Needs a display: this is the X11/AHB path, and 2560x1600 is the swapchain a
# fullscreen game gets. Two frames in flight is DXVK's shape. The verdict is the probe's own: 0 PASS, 3 LOST.
p_shape() {
    local name=$1 what=$2
    shift 2
    [ -x "$probe_bin" ] || { result "$name" "STOP - no probe at $probe_bin"; return 0; }
    [ -f "$layers_dir/xdesx-vendor-wsi.json" ] || { result "$name" "STOP - no test layer at $layers_dir"; return 0; }
    log "--- $name: $what"
    local logf=$out/$name.log rc verdict frames ahb
    # The AHB switch is exported by the session under the name its APK uses (XDESK_AHB_WSI after the rename,
    # XDESX_AHB_WSI before it); this layer build reads the current one, so both are passed. Harmless for the other.
    env XDESK_GPU_PROBE=1 VK_IMPLICIT_LAYER_PATH="$layers_dir" VK_DRIVER_FILES="$layers_dir/vendor.json" \
        XDESK_AHB_WSI="${XDESK_AHB_WSI:-1}" XDESX_AHB_WSI="${XDESX_AHB_WSI:-1}" \
        "$probe_bin" --size 2560x1600 --inflight 2 --seconds "$probe_seconds" "$@" >"$logf" 2>&1
    rc=$?
    verdict=$(grep -a '^verdict' "$logf" | tail -1 | sed 's/^verdict  *//')
    frames=$(sed -n 's/^frames  *\([0-9][0-9]*\) presented in \([0-9][0-9]*\) ms.*/\1 frames in \2 ms/p' "$logf" | tail -1)
    ahb=$(grep -ac 'xdesx-ahb: imported swapchain pixmap' "$logf" || true)
    {
        echo "=== $name: $what"
        echo "exit         $rc (0 PASS, 1 FAIL, 3 LOST)"
        echo "verdict      ${verdict:-<no verdict line>}"
        echo "frames       ${frames:-<none>}"
        echo "ahb          $ahb swapchain pixmap(s) imported from AHardwareBuffers"
        echo "=== the last lines"
        tail -5 "$logf" | sed 's/^/  /'
    } >"$out/$name.txt" 2>&1
    case $rc in
        3) result "$name" "LOST - VK_ERROR_DEVICE_LOST after $frames (see $name.txt)"; LAST_LOST=1 ;;
        0)
            if [ "$ahb" -gt 0 ]; then
                result "$name" "ALIVE - $frames, $ahb AHB pixmap(s) (see $name.txt)"; LAST_LOST=0
            else
                # The presents went through the layer's SHM path, so they say nothing about the AHB swapchain this
                # round is about. The usual cause is the session's AHB switch (XDESK_AHB_WSI) not being the name
                # this layer build reads - e.g. a layer built before the rename on an APK that still exports the old
                # one - or an X server without DRI3.
                result "$name" "INCONCLUSIVE - no AHB pixmap was imported: the layer took the SHM path ($frames, see $name.txt)"; LAST_LOST=0
            fi ;;
        *) result "$name" "FAIL - ${verdict:-no verdict line} (see $name.txt)"; LAST_LOST=0 ;;
    esac
}

# The four shapes, each $probe_seconds long: with and without each of the layer's own presentation extensions. This
# is the same question the game steps ask, without Steam, a game or a DLL swap - so a loss here names the layer.
p_all() {
    p_shape p_base "present id 1, present wait, present fence: DXVK 3.1.1's shape"
    p_shape p_nowait "present fence only: no present id, no present wait" --no-wait
    p_shape p_nomaint "present id 1 and present wait only: no present fence" --no-maintenance
    p_shape p_id2 "present id 2, present wait 2, present fence" --id2
}

# Proton's DXVK 3.1.1 with one group of the layer's own presentation extensions answered as absent. 3.1.1 is the
# DXVK that loses the device; the switch is in the layer, so no version is changed to test it.
v_switch() {
    local name=$1 token=$2 what=$3
    WANT_VERSION=3.1.1
    place_version 3.1.1 || { result "$name" "STOP - 3.1.1 is not staged"; LAST_LOST=0; LAST_DEAD=1; SVERDICT=STOP; return 0; }
    switch_token=$token
    run_step "$name" "$what" XDESK_GPU_PROBE=1 VK_IMPLICIT_LAYER_PATH="$layers_dir" \
        VK_DRIVER_FILES="$layers_dir/vendor.json" XDESK_WSI_HIDE_EXT="$token" \
        XDESK_AHB_WSI="${XDESK_AHB_WSI:-1}" XDESX_AHB_WSI="${XDESX_AHB_WSI:-1}"
    switch_token=
}

# The switch scan: the control first (nothing hidden through the test layer - it must still lose the device, or the
# test layer or the staging is not what this round assumes), then one group at a time, and the run stops at the
# first ALIVE because that is the answer: the loss is in that implementation, and hiding it is only the fallback.
v_scan() {
    v_switch w_ref "" "DXVK 3.1.1 through the test layer, nothing hidden (the control)"
    if [ "$SVERDICT" != LOST ]; then
        log "    the control is $SVERDICT, not LOST: the test layer or the staging is not the game's own path, stop"
        return 0
    fi
    local spec name rest token what
    for spec in "w_wait:present_wait:VK_KHR_present_id/present_wait absent" \
                "w_wait2:present_wait2:VK_KHR_present_id2/present_wait2 absent" \
                "w_mw:swapchain_maintenance1:swapchain_maintenance1 (KHR+EXT) absent: no present fence" \
                "w_timing:present_timing:VK_EXT_present_timing absent (a control: DXVK does not use it)"; do
        name=${spec%%:*}
        rest=${spec#*:}
        token=${rest%%:*}
        what=${rest#*:}
        v_switch "$name" "$token" "DXVK 3.1.1, $what"
        if [ "$SVERDICT" = ALIVE ]; then
            log "    $name is ALIVE: this layer's implementation of $token is where the device is lost"
            return 0
        fi
    done
    v_switch w_all all "DXVK 3.1.1, all four groups absent"
}

NODEV_VERSIONS=
FIRST_LOST=

# Sourcing this file (a test, a check script) gets the helpers and nothing else: the dispatch below would
# otherwise run against whatever $1 the caller happens to have.
if [ "${BASH_SOURCE[0]}" != "$0" ]; then return 0 2>/dev/null || exit 0; fi

mkdir -p "$out" || exit 1
: >"$summary"
: >"$ladder_file"

vendor_session || echo "not a vendor session (xdesx-gpu-env failed): facts and ll still run" >&2
case "${1:-}" in
    ll)     ll ;;
    facts)  facts ;;
    d2_6_2) need_display d2_6_2 && build_paint && take_orig && v_version 2.6.2 ;;
    d2_7|d2_7_1|d3_0|d3_0_1|d3_0_2|d3_1|d3_1_1|d3_2|d3_2_1)
        ver=${1#d}; ver=${ver//_/.}
        need_display "$1" && build_paint && take_orig && v_version "$ver" ;;
    ladder) need_display ladder && build_paint && take_orig && v_ladder ;;
    k_lvl11|k_sincos|k_srs|k_desc)
        need_display "$1" && build_paint && take_orig && "v_$1" ;;
    dbg_2_7|dbg_2_7_1|dbg_3_0|dbg_3_0_2|dbg_3_1|dbg_3_1_1|dbg_3_2|dbg_3_2_1)
        ver=${1#dbg_}; ver=${ver//_/.}
        need_display "$1" && build_paint && take_orig && v_dbg "$ver" ;;
    spv_2_6_2|spv_2_7|spv_3_0|spv_3_0_1|spv_3_0_2|spv_3_1|spv_3_1_1|spv_3_2|spv_3_2_1)
        ver=${1#spv_}; ver=${ver//_/.}
        need_display "$1" && build_paint && take_orig && v_spv "$ver" ;;
    ctrl262) need_display ctrl262 && build_paint && take_orig && v_ctrl262 ;;
    verify) v_verify ;;
    probe|p_all) need_display probe && p_all ;;
    p_base|p_nowait|p_nomaint|p_id2)
        need_display "$1" || exit 0
        case $1 in
            p_base)    p_shape p_base "present id 1, present wait, present fence: DXVK 3.1.1's shape" ;;
            p_nowait)  p_shape p_nowait "present fence only: no present id, no present wait" --no-wait ;;
            p_nomaint) p_shape p_nomaint "present id 1 and present wait only: no present fence" --no-maintenance ;;
            p_id2)     p_shape p_id2 "present id 2, present wait 2, present fence" --id2 ;;
        esac ;;
    w_ref|w_wait|w_wait2|w_mw|w_timing)
        need_display "$1" && build_paint && take_orig || exit 0
        case $1 in
            w_ref)    v_switch w_ref "" "DXVK 3.1.1 through the test layer, nothing hidden (the control)" ;;
            w_wait)   v_switch w_wait present_wait "DXVK 3.1.1, VK_KHR_present_id/present_wait absent" ;;
            w_wait2)  v_switch w_wait2 present_wait2 "DXVK 3.1.1, VK_KHR_present_id2/present_wait2 absent" ;;
            w_mw)     v_switch w_mw swapchain_maintenance1 "DXVK 3.1.1, swapchain_maintenance1 (KHR+EXT) absent" ;;
            w_timing) v_switch w_timing present_timing "DXVK 3.1.1, VK_EXT_present_timing absent (a control)" ;;
        esac ;;
    w_scan) need_display w_scan && build_paint && take_orig && v_scan ;;
    all)
        need_display all && build_paint && take_orig || exit 1
        facts
        v_verify
        p_all
        v_scan
        v_ctrl262
        ;;
    *)
        echo "usage: $0 ll|facts|d2_6_2|d2_7|d2_7_1|d3_0|d3_0_1|d3_0_2|d3_1|d3_1_1|d3_2|d3_2_1|ladder|dbg_2_7|dbg_3_2_1|spv_2_6_2|spv_3_2_1|ctrl262|verify|probe|p_base|p_nowait|p_nomaint|p_id2|w_ref|w_wait|w_wait2|w_mw|w_timing|w_scan|all" >&2
        exit 2
        ;;
esac
log "done: $summary"
echo done
