#!/bin/bash
# Round 114 - Townscaper's VK_ERROR_DEVICE_LOST is DXVK's version: Proton's DXVK 3.1.1 loses the device ~20 s in,
# the game-local DXVK 2.6.2 runs. This round asks which part of what 3.1 does that 2.6.2 never did the driver breaks,
# by not advertising those extensions to the game (one group at a time) and by moving DXVK's own switches.
#
# Run it in the DESKTOP's own terminal (the game needs the session's DISPLAY). It asks nothing. From the first game
# step on a fullscreen game covers this terminal, so every result is written as it happens to $out/summary.txt and
# every game it starts is ended by it (pkill -f '[T]ownscaper.exe').
#
# The two game-local DLLs (d3d11.dll, dxgi.dll = DXVK 2.6.2) are moved aside for the whole run - so every game step
# runs Proton's DXVK 3.1.1 - and restored at the end, by the ctrl262 step and again by the trap; if the shell dies
# mid-run they are restored when it exits. Nothing else in the game directory is touched.
#
#   bash ~/cbt/r114/desk.sh facts      the session, the two DXVKs, and the ICD's own extension list
#   bash ~/cbt/r114/desk.sh probe      the isolated MSAA probe, no Steam and no window: 4x MSAA + sample locations
#   bash ~/cbt/r114/desk.sh ref        the reference: DXVK 3.1.1, nothing masked or switched (expect LOST)
#   bash ~/cbt/r114/desk.sh m_rest     masks every 3.1-only extension except VK_EXT_sample_locations
#   bash ~/cbt/r114/desk.sh m_sample   masks VK_EXT_sample_locations only
#   bash ~/cbt/r114/desk.sh m_fc2      masks the two new shader-compilation extensions
#   bash ~/cbt/r114/desk.sh m_bcs      masks VK_EXT_border_color_swizzle only
#   bash ~/cbt/r114/desk.sh m_present  masks present timing / present id+wait 2 / swapchain maintenance1
#   bash ~/cbt/r114/desk.sh k_defrag   DXVK's memory defragmentation off (new in 2.7, not an extension)
#   bash ~/cbt/r114/desk.sh k_tiler    DXVK's tiler mode off (the 3.1 render-area restriction)
#   bash ~/cbt/r114/desk.sh ctrl262    the two DLLs back: DXVK 2.6.2, the control that must be ALIVE
#   bash ~/cbt/r114/desk.sh all        facts probe ref, then m_rest; if that is ALIVE the four masks, then the two
#                                      switches, then ctrl262 (~20 min, one Steam restart per step)
#
# How a step is judged: LOST/ALIVE from the Proton log and, independently, whether the title screen painted (the
# paint probe's non-black share of the game's own window). Every masked step also records whether DXVK stopped
# seeing the masked names - its own "Enabled extensions" list in the game's log is the proof that the mask reached
# the process inside Steam's container.
#
# What each result decides:
#   probe       PASS => the driver survives 4x MSAA with the centered sample-location grid DXVK asks for, so
#               VK_EXT_sample_locations alone is not the loss; FAIL/HANG => it is.
#   ref         should LOST at ~20 s, paint 0 %: if it survives, the setup changed and everything below is suspect.
#   m_rest      ALIVE => the cause is one of the extensions DXVK 2.6.2 never used, and the four masks name it.
#               LOST => no extension is the cause; the switches below and 3.0's new shader compiler are what is left.
#   m_sample    names VK_EXT_sample_locations (the probe's question, in the game's own shape).
#   m_fc2       names VK_KHR_shader_float_controls2 + VK_KHR_shader_subgroup_uniform_control_flow.
#   m_bcs       names VK_EXT_border_color_swizzle.
#   m_present   names the present-path set.
#   k_defrag    ALIVE => DXVK's resource eviction is the trigger, not an extension (a DXVK setting, not a layer fix).
#   k_tiler     ALIVE => the 3.1 tiler render-area restriction is (also a DXVK setting).
#   ctrl262     must be ALIVE with paint; it is the harness's own check and the reason the DLLs are restored.
#
# Nothing here types, taps or installs. Outside ~/cbt/r114 the writes are Steam's own log, the game's Proton log
# ($HOME/steam-1291340.log), the two DLLs (moved aside and put back) and Steam's restart.
set -u

root=$HOME/cbt/r114
out_root=${OUT:-$root/out}
stamp=$(date +%Y%m%d-%H%M%S)
out=$out_root/$stamp
summary=$out/summary.txt
inc=${INC:-$root/inc}
layer=$root/layer
src=$root/src
paint=$root/paint
steam_dir=${STEAM_DIR:-$HOME/.local/share/Steam}
steam_launcher=${XDESX_STEAM:-$HOME/.local/bin/xdesx-steam}
proton="$steam_dir/compatibilitytools.d/DroidDeck-Proton 11-14.2"
game_dir=$steam_dir/steamapps/common/Townscaper
game_id=1291340
proton_log=$HOME/steam-$game_id.log
compatdata=$steam_dir/steamapps/compatdata/$game_id
player_log="$compatdata/pfx/drive_c/users/steamuser/AppData/LocalLow/Raw Fury/Townscaper/Player.log"
game_wait=${GAME_WAIT:-60}
size=$(xdpyinfo 2>/dev/null | sed -n 's/^  dimensions: *\([0-9]*x[0-9]*\).*/\1/p' | head -1)

# What DXVK 3.1.1 enables here that DXVK 2.6.2 (the game-local DLLs) never did, grouped by the step that tests it.
# Measured in round 114 from the ICD's own list (probes/list-extensions.c) and DXVK's "Enabled extensions" line.
mask_rest="VK_KHR_shader_float_controls2,VK_KHR_shader_subgroup_uniform_control_flow,VK_EXT_border_color_swizzle,VK_EXT_present_timing,VK_KHR_present_id2,VK_KHR_present_wait2,VK_KHR_swapchain_maintenance1,VK_EXT_swapchain_maintenance1"
mask_sample="VK_EXT_sample_locations"
mask_fc2="VK_KHR_shader_float_controls2,VK_KHR_shader_subgroup_uniform_control_flow"
mask_bcs="VK_EXT_border_color_swizzle"
mask_present="VK_EXT_present_timing,VK_KHR_present_id2,VK_KHR_present_wait2,VK_KHR_swapchain_maintenance1,VK_EXT_swapchain_maintenance1"

mkdir -p "$out" || exit 1
: >"$summary"

log() { printf '%s %s\n' "$(date +%H:%M:%S)" "$*" | tee -a "$summary"; }
result() { printf 'RESULT %-10s %s\n' "$1" "$2" | tee -a "$summary"; }

ran_game=0
dlls_moved=0
LAST_LOST=0
masked=

stop_game() {
    pkill -f '[T]ownscaper.exe' 2>/dev/null || return 0
    for _ in $(seq 1 10); do pgrep -f '[T]ownscaper.exe' >/dev/null || return 0; sleep 1; done
    pkill -9 -f '[T]ownscaper.exe' 2>/dev/null
    sleep 1
}

restore_dlls() {
    [ "$dlls_moved" = 1 ] || return 0
    for f in d3d11.dll dxgi.dll; do
        [ -f "$root/dlls/$f" ] && mv -f "$root/dlls/$f" "$game_dir/$f"
    done
    dlls_moved=0
}
trap '[ "$ran_game" = 1 ] && stop_game; restore_dlls' EXIT INT TERM

# The game-local DXVK goes aside for the whole run: with it in place Proton's own DXVK is never loaded.
take_dlls() {
    mkdir -p "$root/dlls" || return 1
    for f in d3d11.dll dxgi.dll; do
        if [ -f "$game_dir/$f" ]; then
            mv -f "$game_dir/$f" "$root/dlls/$f" || { log "STOP: cannot move $game_dir/$f aside"; return 1; }
            dlls_moved=1
        fi
    done
    [ "$dlls_moved" = 1 ] || log "NOTE: no game-local d3d11.dll/dxgi.dll: the game already runs Proton's DXVK"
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
    [ -f "$root/paint.c" ] || { log "STOP: no paint.c in $root"; return 1; }
    if [ -x "$paint" ] && [ "$paint" -nt "$root/paint.c" ]; then return 0; fi
    log "building the paint probe"
    gcc -O2 -Wall -Wextra -std=gnu11 -I "$inc" -o "$paint" "$root/paint.c" -lX11 >>"$out/build.txt" 2>&1 ||
        { log "STOP: paint did not build, see $out/build.txt"; return 1; }
}

# The mask layer and the two probes are probes, not the bundle: all three are built here, from the source this round
# commits (linux/vendor-wsi/probes/), against the same pinned Vulkan headers the guest's other probes use.
build_probes() {
    if [ ! -f "$layer/libVkLayer_xdesx_extmask.so" ] ||
       [ "$layer/extmask-layer.c" -nt "$layer/libVkLayer_xdesx_extmask.so" ]; then
        log "building the extension-mask layer"
        ( cd "$layer" && gcc -std=gnu11 -O2 -Wall -Wextra -Werror -fPIC -fvisibility=hidden -shared \
            -I "$inc" extmask-layer.c -ldl -lpthread -o libVkLayer_xdesx_extmask.so ) >>"$out/build.txt" 2>&1 ||
            { log "STOP: the mask layer did not build, see $out/build.txt"; return 1; }
    fi
    local p
    for p in sample-locations-probe list-extensions; do
        [ -f "$src/$p.c" ] || { log "STOP: no $src/$p.c"; return 1; }
        if [ ! -x "$src/$p" ] || [ "$src/$p.c" -nt "$src/$p" ]; then
            log "building the $p probe"
            ( cd "$src" && gcc -std=gnu11 -O2 -Wall -Wextra -I "$inc" "$p.c" -l:libvulkan.so.1 -o "$p" ) \
                >>"$out/build.txt" 2>&1 || { log "STOP: $p did not build, see $out/build.txt"; return 1; }
        fi
    done
    return 0
}

facts() {
    {
        echo "date          $(date)"
        echo "host          $(uname -srm)"
        echo "session       DISPLAY=${DISPLAY:-unset} XDESX_VENDOR_VULKAN=${XDESX_VENDOR_VULKAN:-unset}"
        echo "bundle        $(cat /usr/local/bin/xdesx-gpu.id 2>/dev/null)"
        echo "gpu dir       ${XDESX_GPU_DIR:-unset}"
        echo "icd           ${VK_DRIVER_FILES:-unset}"
        echo "screen        ${size:-unknown}"
        echo
        echo "=== the game's DXVK: what sits in the game directory now (moved aside for this run), and Proton's own"
        for f in d3d11.dll dxgi.dll; do
            if [ -f "$game_dir/$f" ]; then
                echo "  game-local $f  $(sha256sum "$game_dir/$f" | cut -c1-16)  $(stat -c %y "$game_dir/$f" | cut -c1-19)"
            else
                echo "  game-local $f  absent"
            fi
        done
        echo "  proton     $(cat "$proton/files/lib/wine/dxvk/version" 2>/dev/null)"
        echo "  dll sha    $(sha256sum "$proton/files/lib/wine/dxvk/i386-windows/d3d11.dll" 2>/dev/null | cut -c1-16)"
        echo
        echo "=== what the ICD itself advertises (no layer, no game: the loader's view of the driver)"
        if [ -x "$src/list-extensions" ]; then
            "$src/list-extensions" 2>/dev/null | sed -n '1p'
            echo "  -- the ones DXVK 3.1.1 enables here that DXVK 2.6.2 never did:"
            for e in $(printf '%s,%s' "$mask_rest" "$mask_sample" | tr ',' ' '); do
                "$src/list-extensions" --names 2>/dev/null | grep -qx "$e" && echo "     $e"
            done
        else
            echo "  (list-extensions not built - run 'desk.sh probe' once, or see $out/build.txt)"
        fi
        echo
        echo "=== the probes this round runs"
        sha256sum "$layer/libVkLayer_xdesx_extmask.so" "$src/sample-locations-probe" "$src/list-extensions" 2>/dev/null
    } >"$out/facts.txt" 2>&1
    sed 's/^/    /' "$out/facts.txt" | tee -a "$summary"
    result facts "$out/facts.txt"
}

# The isolated question: does the driver survive the MSAA work DXVK 3.1 does and 2.6.2 never did? No window is
# needed, so this runs headless, in the same session environment as the game, and its verdict is independent of
# Steam, Wine and the container.
probe() {
    local bin=$src/sample-locations-probe variant args what rc
    : >"$out/probe.txt"
    for variant in "--no-sample-locations:4x MSAA, sample locations off (control)" \
                   ":4x MSAA, sample locations on (what DXVK 3.1 does)" \
                   "--depth:4x MSAA + depth, sample locations on"; do
        args=${variant%%:*}
        what=${variant#*:}
        printf '=== %s\n' "$what" >>"$out/probe.txt"
        # shellcheck disable=SC2086
        timeout 300 "$bin" $args --frames 300 2>&1 | grep -v '^library "' | tail -8 >>"$out/probe.txt"
        rc=${PIPESTATUS[0]}
        printf 'exit %s\n\n' "$rc" >>"$out/probe.txt"
    done
    sed 's/^/    /' "$out/probe.txt" | tee -a "$summary"
    if [ "$(grep -ac '^PASS 300 frames' "$out/probe.txt")" = 3 ]; then
        result probe "PASS - 300 frames of 4x MSAA in each variant, sample locations included"
    elif grep -qa '^PASS 300 frames' "$out/probe.txt"; then
        result probe "PARTIAL - see $out/probe.txt (the failing variant names the broken path)"
    else
        result probe "FAIL - see $out/probe.txt"
    fi
}

# Steam passes its own environment to Proton and the game, so an environment variant needs the client restarted.
start_steam() {
    if pgrep -x steam >/dev/null 2>&1; then
        pkill -x steam 2>/dev/null
        for _ in $(seq 1 30); do pgrep -x steam >/dev/null 2>&1 || break; sleep 1; done
        if pgrep -x steam >/dev/null 2>&1; then log "    Steam did not exit"; return 1; fi
    fi
    [ -x "$steam_launcher" ] || { log "    no launcher at $steam_launcher"; return 1; }
    ( env -u DXVK_HUD PROTON_LOG=1 DXVK_LOG_LEVEL=info XDESX_GPU_DIAGNOSTICS=1 "$@" \
          nohup "$steam_launcher" >"$out/steam-${step:-steam}.log" 2>&1 & )
    for _ in $(seq 1 60); do pgrep -f steamwebhelper >/dev/null 2>&1 && break; sleep 1; done
    sleep 15
    pgrep -x steam >/dev/null 2>&1 || { log "    Steam is not up"; return 1; }
    log "    Steam is up: PROTON_LOG=1 DXVK_LOG_LEVEL=info ${*:-no variant}"
}

# The game process itself, not the shell or the container that launched it: /proc/<pid>/comm is the binary.
game_pid() {
    local p
    for p in $(pgrep -f '[T]ownscaper.exe' 2>/dev/null); do
        [ "$(cat "/proc/$p/comm" 2>/dev/null)" = "Townscaper.exe" ] && { echo "$p"; return 0; }
    done
    return 1
}

run_game() {
    local step=$1 what=$2
    local start swap='' loss='' died='' clock_swap='' clock_loss='' pid=0 rss=0 rss_max=0 off=0 delta=''
    local painted='' painted_at='' best=0 best_at='' last_sample=0 samples=0
    local devices dxvk_version

    rm -f "$proton_log"
    ( "$steam_launcher" -applaunch "$game_id" >"$out/applaunch-$step.txt" 2>&1 & )
    start=$SECONDS
    for _ in $(seq 1 60); do pid=$(game_pid) && break; sleep 1; done
    if [ -z "${pid:-}" ]; then
        result "$step" "NO GAME - Townscaper.exe did not start (see $out/applaunch-$step.txt)"
        return 0
    fi
    log "    the game is up after $((SECONDS - start)) s (pid $pid)"

    while [ $((SECONDS - start)) -lt "$game_wait" ]; do
        if [ -f "$proton_log" ]; then
            local now
            now=$(stat -c %s "$proton_log" 2>/dev/null || echo 0)
            if [ "$now" -gt "$off" ]; then
                delta=$(tail -c "+$((off + 1))" "$proton_log" 2>/dev/null | tail -c 2000000)
                off=$now
                if [ -z "$swap" ] && printf '%s' "$delta" | grep -qa 'xdesx-ahb: create fmt=37'; then
                    swap=$((SECONDS - start))
                    clock_swap=$(date '+%H:%M:%S')
                    painted_at=$((SECONDS - start + 4))
                fi
                if [ -z "$loss" ] && printf '%s' "$delta" | grep -qa 'VK_ERROR_DEVICE_LOST'; then
                    loss=$((SECONDS - start))
                    clock_loss=$(date '+%d %H:%M:%S')
                fi
            fi
        fi
        local t=$((SECONDS - start))
        if [ -n "$swap" ] && [ "$t" -ge "$painted_at" ] && [ $((t - last_sample)) -ge 5 ]; then
            last_sample=$t
            local line lit
            line=$(timeout 20 "$paint" --pid "$pid" 2>/dev/null | head -1)
            lit=$(printf '%s' "$line" | sed -n 's/.*nonblack=\([0-9.]*\)%.*/\1/p')
            if [ -n "${lit:-}" ]; then
                printf '%4ss %s\n' "$t" "$line" >>"$out/$step.paint.txt"
                samples=$((samples + 1))
                if awk -v a="$lit" -v b="$best" 'BEGIN{exit !(a>b)}'; then best=$lit; best_at=$t; painted=$line; fi
            else
                printf '%4ss %s\n' "$t" "${line:-paint: no answer}" >>"$out/$step.paint.txt"
            fi
        fi
        pgrep -f '[T]ownscaper.exe' >/dev/null || { died=$((SECONDS - start)); break; }
        rss=$(awk '/^VmRSS:/ {print $2}' "/proc/$pid/status" 2>/dev/null)
        case "${rss:-}" in ''|*[!0-9]*) ;; *) [ "$rss" -gt "$rss_max" ] && rss_max=$rss ;; esac
        sleep 1
    done

    stop_game
    sleep 2
    log "    the game is ended"

    {
        echo "=== $step: $what"
        echo "swapchain      ${swap:+t=${swap}s}${clock_swap:+ at $clock_swap}"
        echo "device lost    ${loss:+t=${loss}s}${clock_loss:+ at $clock_loss}"
        echo "exit           ${died:+t=${died}s}"
        echo "peak VmRSS     ${rss_max} kB"
        echo "paint          ${painted:-<no window>}"
    } >"$out/$step.txt" 2>&1
    if [ -f "$proton_log" ]; then
        grep -avE '^[0-9.]+:[0-9a-f]+:[0-9a-f]+:trace:' "$proton_log" |
            grep -avE '^context_flags |^(err|warn):threadname' >"$out/$step.proton.log"
        cp "$player_log" "$out/$step.Player.log" 2>/dev/null
        devices=$(grep -ac 'DD_PLACED device active' "$out/$step.proton.log")
        dxvk_version=$(grep -am1 'DXVK: v' "$out/$step.proton.log" | sed 's/.*DXVK: //')
        {
            echo "dxvk           ${dxvk_version:-?}"
            echo "devices        $devices (2 = render + Media Foundation)"
            echo "=== did the mask reach the game? DXVK lists the extensions it enabled:"
            grep -a 'Enabled extensions:' -A40 "$out/$step.proton.log" | grep -aE '(^|  )VK_[A-Z0-9_]+$' | head -40
            if [ -n "$masked" ]; then
                echo "-- masked names still enabled (0 is what a working mask looks like):"
                for e in $(printf '%s' "$masked" | tr ',' ' '); do
                    printf '     %-52s %s\n' "$e" \
                        "$(grep -acE "(^|[[:space:]])$e[[:space:]]*\$" "$out/$step.proton.log")"
                done
            fi
            echo "=== the loader's verdict on our layers (a layer that did not load says so here)"
            grep -a 'VK_LAYER_\|layer .* not found' "$out/$step.proton.log" | grep -av 'Enabled extensions' | head -5
            echo "=== the swapchain"
            grep -aE 'Presenter: Actual swapchain|Buffer size:|Image count:|Timing:|Present mode:' \
                "$out/$step.proton.log" | head -8
            echo "=== the driver's own errors"
            grep -aE 'VK_ERROR|err:   (Dxvk|D3D11)' "$out/$step.proton.log" | sort | uniq -c | sort -rn | head -12
            echo "=== Unity's last line"
            tail -2 "$out/$step.Player.log" 2>/dev/null | tr -s ' \r' ' '
            echo "=== DXVK's own settings that landed"
            grep -aE 'Binding model|compiler threads' "$out/$step.proton.log" | head -4
        } >>"$out/$step.txt" 2>&1
        log "    dxvk: ${dxvk_version:-?}, devices: $devices"
        rm -f "$proton_log"
    else
        echo "absent: PROTON_LOG did not reach the game" >>"$out/$step.txt"
    fi

    local verdict
    if [ -n "$loss" ]; then
        verdict="LOST - VK_ERROR_DEVICE_LOST at ${loss}s${swap:+, ${loss}s after the swapchain at ${swap}s}"
    elif [ -n "$died" ] && [ -n "$swap" ]; then
        verdict="EXITED - the game ended at ${died}s after its swapchain appeared, no device loss"
    elif [ -n "$died" ]; then
        verdict="EXITED - the game ended at ${died}s before any swapchain and without a device loss"
    elif [ -n "$swap" ] && [ "$samples" -gt 0 ] && awk -v a="${best:-0}" 'BEGIN{exit !(a>5)}'; then
        verdict="ALIVE - no device loss in ${game_wait}s, the title screen painted (nonblack ${best}% at ${best_at}s)"
    elif [ -n "$swap" ] && [ "$samples" -gt 0 ]; then
        verdict="ALIVE - no device loss in ${game_wait}s, but the window stayed black (nonblack ${best:-0}%)"
    elif [ -n "$swap" ]; then
        verdict="ALIVE - no device loss in ${game_wait}s; the paint probe found no game window (look by eye)"
    else
        verdict="ALIVE - no device loss in ${game_wait}s and no screen-sized swapchain either (read the log)"
    fi
    log "    swapchain at ${swap:-none}s, loss at ${loss:-none}s, paint ${best:-n/a}%, peak VmRSS ${rss_max} kB"
    result "$step" "$verdict"
    [ -n "$clock_loss" ] && result "$step" "logcat window: around $clock_loss on the phone's clock"
    LAST_LOST=0
    [ -n "$loss" ] && LAST_LOST=1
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
    start_steam "$@" || { result "$step" "NO STEAM - the variant could not start"; return 0; }
    run_game "$step" "$what"
}

# Every masked step hands the game a layer of its own: the mask layer carries its own name so the bundle's WSI
# layer stays exactly as shipped, and it is added to VK_LAYER_PATH *and* VK_ADD_LAYER_PATH because Steam's
# pressure-vessel container captures explicit layers from either and then rewrites VK_LAYER_PATH itself.
mask_env() {
    printf '%s\n' VK_LAYER_PATH="$layer" VK_ADD_LAYER_PATH="$layer" \
        VK_INSTANCE_LAYERS=VK_LAYER_XDESX_extmask XDESX_EXTMASK="$1"
}

v_ref()       { masked=; run_step ref "DXVK 3.1.1, nothing masked or switched"; }
v_m_rest()    { masked=$mask_rest; mapfile -t e < <(mask_env "$mask_rest"); run_step m_rest \
                    "masked: every 3.1-only extension except sample locations" "${e[@]}"; }
v_m_sample()  { masked=$mask_sample; mapfile -t e < <(mask_env "$mask_sample"); run_step m_sample \
                    "masked: VK_EXT_sample_locations" "${e[@]}"; }
v_m_fc2()     { masked=$mask_fc2; mapfile -t e < <(mask_env "$mask_fc2"); run_step m_fc2 \
                    "masked: the two new shader-compilation extensions" "${e[@]}"; }
v_m_bcs()     { masked=$mask_bcs; mapfile -t e < <(mask_env "$mask_bcs"); run_step m_bcs \
                    "masked: VK_EXT_border_color_swizzle" "${e[@]}"; }
v_m_present() { masked=$mask_present; mapfile -t e < <(mask_env "$mask_present"); run_step m_present \
                    "masked: present timing, present id/wait 2, swapchain maintenance1" "${e[@]}"; }
v_k_defrag()  { masked=; run_step k_defrag "DXVK: dxvk.enableMemoryDefrag = False" \
                    DXVK_CONFIG="dxvk.enableMemoryDefrag = False"; }
v_k_tiler()   { masked=; run_step k_tiler "DXVK: dxvk.tilerMode = False" \
                    DXVK_CONFIG="dxvk.tilerMode = False"; }

v_ctrl262() {
    if [ "$dlls_moved" = 1 ]; then
        restore_dlls
        log "    the game-local DXVK is back in place"
    elif [ ! -f "$game_dir/d3d11.dll" ]; then
        result ctrl262 "NO CONTROL - there is no game-local DXVK 2.6.2 to compare against"
        return 0
    fi
    masked=
    run_step ctrl262 "DXVK 2.6.2 (the game-local DLLs), the control that must be ALIVE"
}

need_display() {
    [ -n "${DISPLAY:-}" ] && return 0
    result "$1" "NO DISPLAY - run this step in the desktop's own terminal (DISPLAY is unset here)"
    return 1
}

vendor_session || echo "not a vendor session (xdesx-gpu-env failed): facts and probe still run" >&2
case "${1:-}" in
    facts)
        build_probes
        facts
        ;;
    probe)
        build_probes || exit 1
        probe
        ;;
    ref)
        need_display ref && build_paint && take_dlls && v_ref
        ;;
    m_rest|m_sample|m_fc2|m_bcs|m_present|k_defrag|k_tiler)
        need_display "$1" && build_paint && build_probes && take_dlls && "v_$1"
        ;;
    ctrl262)
        need_display ctrl262 && build_paint && v_ctrl262
        ;;
    all)
        need_display all && build_paint && build_probes && take_dlls || exit 1
        facts
        probe
        v_ref
        if [ "$LAST_LOST" = 1 ]; then
            v_m_rest
            if [ "$LAST_LOST" = 0 ]; then
                v_m_sample; v_m_fc2; v_m_bcs; v_m_present
            else
                log "    m_rest LOST: no extension is the cause, skipping the four masks"
            fi
        else
            log "    ref survived: the setup changed, run the mask steps by hand"
        fi
        v_k_defrag
        v_k_tiler
        v_ctrl262
        ;;
    *)
        echo "usage: $0 facts|probe|ref|m_rest|m_sample|m_fc2|m_bcs|m_present|k_defrag|k_tiler|ctrl262|all" >&2
        exit 2
        ;;
esac
log "done: $summary"
