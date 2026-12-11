#!/bin/bash
# Round 116 - Townscaper loses the device ~21 s in: bisect DXVK itself.
#
# Round 115 closed the extension axis. With all eight 3.1-only device extensions hidden - by a mask that
# really hides them (names, feature structs, property structs, vkCreateDevice, all measured) - and with
# DXVK 3.x's own switches (unified image layouts off, one compiler thread at feature level 11_0, latency
# sleep off) the device still dies at 21-23 s, while DXVK 2.6.2 - the game's own DLLs - runs. So what is
# left is DXVK itself between 2.6.2 and 3.1.1, and the largest change in that range is 3.0's new shader
# compiler (dxbc-spirv replaced the GLSL generator).
#
# This desk asks the version question directly: one official DXVK release per step, its x32 d3d11.dll and
# dxgi.dll copied into the game directory, the game launched by Proton as usual, and one verdict - ALIVE,
# LOST or DEAD - plus whether the title screen painted. Steam does not need a restart between version
# steps (the DLLs are read at launch); steps that change DXVK's environment do, and that is the only
# thing the runner restarts for.
#
#   ll              the staged versions and what the game directory holds now
#   facts           session, driver, staged versions with hashes, Proton's DXVK, screen
#   d2_6_2          official DXVK 2.6.2 staged by this script: the staging proof and the control
#   ladder          2.7 -> 3.1.1 in order, stopping at the first version that loses the device
#   d2_7 .. d3_1_1  one step of that ladder by name
#   k_lvl11         the first bad version + d3d11.maxFeatureLevel = 11_0 (older shader models)
#   k_sincos        the first bad version + dxvk.lowerSinCos = True (no Sin/Cos builtins)
#   k_srs           the first bad version + d3d11.forceSampleRateShading = True
#   spv_2_6_2, spv_3_0   that version with DXVK_SHADER_DUMP_PATH set: its SPIR-V, for the diff
#   ctrl262         the game's own DLLs back (DXVK 2.6.2) - must be ALIVE
#   all             facts, d262, ladder, then the switches and the two dumps the ladder's bracket asks
#                   for, then ctrl262 (~15 min, one game launch per step)
#
# How a step is judged, from DXVK's own log after the run rather than from the live file (Wine's stdout
# is block-buffered, which is why round 115 reported "no swapchain" for runs that had one): the device
# loss count, whether a device could be created at all, the swapchain's buffer size, the DXVK version
# string that actually loaded - and, independently, the paint probe's non-black share of the game's own
# window. A step whose loaded DXVK version is not the one that was staged is reported as MISMATCH: the
# DLL override did not take, so its verdict means nothing.
#
# The two DLLs that are in the game directory when the run starts are moved to $root/orig and put back by
# the ctrl262 step and again by the trap (EXIT INT TERM HUP). Nothing else in the game directory is
# touched, and no step writes outside ~/cbt/r116, Steam's log, Steam itself and those two DLLs.
set -u

root=${ROOT:-$HOME/cbt/r116}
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

# The versions in release order. 2.6.2 is the game's own DLLs and the control; 3.0 is the new compiler.
ladder_all="2.6.2 2.7 2.7.1 3.0 3.0.1 3.0.2 3.1 3.1.1"

# The DLLs the owner approved this run against: what the game directory held when the round started.
orig_d3d11=858d1a848dd5023191cb16cd986e0f00008faf5df8a87b5c835b56cf4b646910
orig_dxgi=67d7ca4a4f8f66baabd381c73b52a8e85870083e868ed474a4bc58b7da486883

mkdir -p "$out" || exit 1
: >"$summary"

log() { printf '%s %s\n' "$(date +%H:%M:%S)" "$*" | tee -a "$summary"; }
result() { printf 'RESULT %-10s %s\n' "$1" "$2" | tee -a "$summary"; }

ran_game=0
took=0
LAST_LOST=0
LAST_DEAD=0
steam_env_key=
step=
PIVOT=
LAST_GOOD=
WANT_VERSION=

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

    local loss=0 dead=0 swap_size='' dxvk='' dxvk_all='' mism=0 verdict=''
    if [ -f "$proton_log" ]; then
        grep -avE '^[0-9.]+:[0-9a-f]+:[0-9a-f]+:trace:' "$proton_log" |
            grep -avE '^context_flags |^(err|warn):threadname' | tail -c 4000000 >"$out/$step_name.proton.log"
        cp "$player_log" "$out/$step_name.Player.log" 2>/dev/null
        loss=$(grep -ac 'VK_ERROR_DEVICE_LOST' "$out/$step_name.proton.log")
        dead=$(grep -ac 'InitializeEngineGraphics failed' "$out/$step_name.proton.log")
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
        echo "device lost    ${loss} occurrence(s) of VK_ERROR_DEVICE_LOST"
        echo "device create  ${dead} occurrence(s) of InitializeEngineGraphics failed"
        echo "swapchain      ${swap_size:-<none>}"
        echo "exit           ${died:+t=${died}s}"
        echo "paint          best nonblack ${best:-0}% at ${best_at}s over ${samples} sample(s)"
        echo "peak VmRSS     ${rss_max} kB"
        echo "=== the driver's own errors"
        grep -aE 'VK_ERROR|err:   (Dxvk|D3D11)' "$out/$step_name.proton.log" 2>/dev/null | sort | uniq -c | sort -rn | head -12
        echo "=== the swapchain and the version"
        grep -aE 'DXVK: v|Presenter: Actual swapchain|Buffer size:|Image count:|Present mode:' "$out/$step_name.proton.log" 2>/dev/null | head -8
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

    if [ "$mism" = 1 ]; then
        verdict="MISMATCH - DXVK $want_v was placed, the log says ${dxvk_all:-nothing}; this step measured nothing"
    elif [ "$dead" -gt 0 ]; then
        verdict="DEAD - the game could not create a device (InitializeEngineGraphics failed)"
    elif [ "$loss" -gt 0 ]; then
        verdict="LOST - VK_ERROR_DEVICE_LOST, ${loss} failed submission(s), ${swap_size:-no} swapchain, best paint ${best}%"
    elif [ "${died:-0}" -gt 0 ] && [ "$best" = 0 ]; then
        verdict="EXITED - the game ended at ${died}s with no device loss and no picture"
    elif [ "$samples" -gt 0 ] && awk -v a="$best" 'BEGIN{exit !(a>5)}'; then
        verdict="ALIVE - no device loss in ${game_wait}s, title screen painted (nonblack ${best}% at ${best_at}s)"
    else
        verdict="ALIVE - no device loss in ${game_wait}s, but the paint probe found no picture (${swap_size:-no} swapchain)"
    fi
    log "    dxvk ${dxvk:-?}, loss ${loss}, swapchain ${swap_size:-none}, paint ${best}%"
    result "$step_name" "$verdict"
    LAST_LOST=0
    LAST_DEAD=0
    if [ "$mism" = 1 ]; then
        LAST_DEAD=1
    elif [ "$loss" -gt 0 ]; then
        LAST_LOST=1
    elif [ "$dead" -gt 0 ]; then
        LAST_DEAD=1
    fi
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
    start_steam "$@" || { result "$step" "NO STEAM - the variant could not start"; LAST_LOST=0; LAST_DEAD=1; return 0; }
    run_game "$step" "$what"
}

# One version, by name, with the version its log must show.
v_version() {
    local v=$1 name=${1//./_}
    WANT_VERSION=$v
    place_version "$v" || { result "d$name" "STOP - $v is not staged"; LAST_LOST=0; LAST_DEAD=1; return 0; }
    run_step "d$name" "official DXVK $v in the game directory"
}

# 2.7 upward: stop at the first version that loses the device, and remember both ends of the bracket.
v_ladder() {
    local v
    for v in $ladder_all; do
        [ "$v" = 2.6.2 ] && continue
        v_version "$v"
        if [ "$LAST_LOST" = 1 ] || [ "$LAST_DEAD" = 1 ]; then
            PIVOT=$v
            break
        fi
        LAST_GOOD=$v
    done
    if [ -n "$PIVOT" ]; then
        result bisect "last good ${LAST_GOOD:-none}, first bad $PIVOT"
    else
        result bisect "no version of 2.7 .. 3.1.1 lost the device - the difference is not DXVK's release"
    fi
}

v_k_lvl11() {
    WANT_VERSION=$PIVOT
    place_version "$PIVOT" || { result k_lvl11 "STOP - $PIVOT is not staged"; return 0; }
    run_step k_lvl11 "DXVK $PIVOT + d3d11.maxFeatureLevel = 11_0" DXVK_CONFIG="d3d11.maxFeatureLevel = 11_0"
}

v_k_sincos() {
    WANT_VERSION=$PIVOT
    place_version "$PIVOT" || { result k_sincos "STOP - $PIVOT is not staged"; return 0; }
    run_step k_sincos "DXVK $PIVOT + dxvk.lowerSinCos = True" DXVK_CONFIG="dxvk.lowerSinCos = True"
}

v_k_srs() {
    WANT_VERSION=$PIVOT
    place_version "$PIVOT" || { result k_srs "STOP - $PIVOT is not staged"; return 0; }
    run_step k_srs "DXVK $PIVOT + d3d11.forceSampleRateShading = True" DXVK_CONFIG="d3d11.forceSampleRateShading = True"
}

# The SPIR-V DXVK generates in the seconds before the loss, for one version.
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
    run_step "spv_$name" "DXVK $v with DXVK_SHADER_DUMP_PATH=$dir" DXVK_SHADER_DUMP_PATH="$dir"
    local n
    n=$(find "$dir" -name '*.spv' 2>/dev/null | wc -l)
    result "spv_$name" "$n SPIR-V modules in $dir ($(du -sh "$dir" 2>/dev/null | cut -f1))"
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

# 3.0 and later are the versions with the new compiler; only they can be affected by the switches below.
at_or_after_3() { case "$1" in 3.*) return 0;; *) return 1;; esac; }

vendor_session || echo "not a vendor session (xdesx-gpu-env failed): facts and ll still run" >&2
case "${1:-}" in
    ll)     ll ;;
    facts)  facts ;;
    d2_6_2) need_display d2_6_2 && build_paint && take_orig && v_version 2.6.2 ;;
    d2_7|d2_7_1|d3_0|d3_0_1|d3_0_2|d3_1|d3_1_1)
        ver=${1#d}; ver=${ver//_/.}
        need_display "$1" && build_paint && take_orig && v_version "$ver" ;;
    ladder) need_display ladder && build_paint && take_orig && v_version 2.6.2 && v_ladder ;;
    k_lvl11|k_sincos|k_srs)
        need_display "$1" && build_paint && take_orig && "v_$1" ;;
    spv_2_6_2|spv_2_7|spv_2_7_1|spv_3_0|spv_3_0_1|spv_3_0_2|spv_3_1|spv_3_1_1)
        ver=${1#spv_}; ver=${ver//_/.}
        need_display "$1" && build_paint && take_orig && v_spv "$ver" ;;
    ctrl262) need_display ctrl262 && build_paint && take_orig && v_ctrl262 ;;
    all)
        need_display all && build_paint && take_orig || exit 1
        facts
        ll
        v_version 2.6.2
        if [ "$LAST_LOST" = 1 ] || [ "$LAST_DEAD" = 1 ]; then
            log "    DXVK 2.6.2 itself did not survive here: the staging or the session is wrong, stop"
        else
            LAST_GOOD=2.6.2
            v_ladder
            if [ -n "$PIVOT" ] && at_or_after_3 "$PIVOT"; then
                v_spv "${LAST_GOOD:-2.6.2}"
                v_spv "$PIVOT"
                v_k_lvl11
                v_k_sincos
                v_k_srs
            elif [ -n "$PIVOT" ]; then
                log "    the bracket is below 3.0, so 3.x's compiler switches are the wrong axis"
                v_spv "${LAST_GOOD:-2.6.2}"
                v_spv "$PIVOT"
            fi
        fi
        v_ctrl262
        ;;
    *)
        echo "usage: $0 ll|facts|d262|d27|d2_7_1|d3_0|d3_0_1|d3_0_2|d3_1|d3_1_1|ladder|k_lvl11|k_sincos|k_srs|spv_3_0|ctrl262|all" >&2
        exit 2
        ;;
esac
log "done: $summary"
echo done
