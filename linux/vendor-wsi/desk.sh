#!/bin/bash
# Round 115 - Townscaper loses the device (~20 s in) with Proton's DXVK 3.1.1 and runs with the game-local DXVK
# 2.6.2. Round 114 blamed an extension and masked eight of them; this round makes the mask honest and asks the
# question again, then walks the two axes that are left if the answer is still no.
#
# A mask has to hide an extension the way the spec means it: not advertising the name is not enough, because a
# client chains the extension's feature struct anyway and asks for those features as TRUE (the driver reports
# them). Round 115's extmask layer therefore also unlinks the feature and property structs from
# vkGetPhysicalDeviceFeatures2, vkGetPhysicalDeviceProperties2 and vkCreateDevice, and the "verify" step below
# proves on this driver that a client which does what DXVK does still gets a device.
#
# Run it in the DESKTOP's own terminal (the game needs the session's DISPLAY). It asks nothing. From the first
# game step on a fullscreen game covers this terminal, so every result is written as it happens to
# $out/summary.txt and every game it starts is ended by it (pkill -f '[T]ownscaper.exe').
#
# The two game-local DLLs (d3d11.dll, dxgi.dll = DXVK 2.6.2) are moved aside for the whole run - so every game
# step runs Proton's DXVK 3.1.1 - and restored by the ctrl262 step and again by the trap; if the shell dies
# mid-run they are restored when it exits. Nothing else in the game directory is touched.
#
#   bash ~/cbt/r115/desk.sh facts      the session, the two DXVKs, and the extension lists (ICD, and ICD+layer)
#   bash ~/cbt/r115/desk.sh verify     the mask layer itself, no Steam and no window: device creation with 8
#                                      names hidden, the way DXVK asks
#   bash ~/cbt/r115/desk.sh probe      the isolated MSAA probe (round 114's question, kept as a driver sanity check)
#   bash ~/cbt/r115/desk.sh ref        the reference: DXVK 3.1.1, nothing masked or switched (expect LOST)
#   bash ~/cbt/r115/desk.sh m_all      masks all eight extensions DXVK 3.1 uses and 2.6.2 never did
#   bash ~/cbt/r115/desk.sh m_suc      masks VK_KHR_shader_subgroup_uniform_control_flow only (never alone before)
#   bash ~/cbt/r115/desk.sh m_swm      masks both swapchain_maintenance1 names only
#   bash ~/cbt/r115/desk.sh m_sample   masks VK_EXT_sample_locations only
#   bash ~/cbt/r115/desk.sh m_fc2      masks the two new shader-compilation extensions
#   bash ~/cbt/r115/desk.sh m_bcs      masks VK_EXT_border_color_swizzle only
#   bash ~/cbt/r115/desk.sh k_layout   DXVK: dxvk.enableUnifiedImageLayouts = False (3.x's new layout path)
#   bash ~/cbt/r115/desk.sh k_comp     DXVK: one compiler thread, feature level 11_0 (3.x's new compiler)
#   bash ~/cbt/r115/desk.sh k_lat      DXVK: dxvk.latencySleep = False (3.x's frame-pacing sleep)
#   bash ~/cbt/r115/desk.sh k_debug    DXVK_LOG_LEVEL=debug, no switch: what the last submission before the loss was
#   bash ~/cbt/r115/desk.sh ctrl262    the two DLLs back: DXVK 2.6.2, the control that must be ALIVE
#   bash ~/cbt/r115/desk.sh all        verify, ref, m_all; if m_all is LOST also m_suc, m_swm and the three
#                                      switches and k_debug; then ctrl262 (~15 min, one Steam restart per step)
#
# How a step is judged: LOST/ALIVE from DXVK's own log - the device loss, the swapchain's buffer size, whether
# the game could create a device at all - and, independently, whether the title screen painted (the paint
# probe's non-black share of the game's own window). Every masked step also proves that the mask reached the
# process: the layer prints one line to stderr, and DXVK's "Enabled extensions" list must not contain the masked
# names. Round 114's version of this check matched nothing, so its mask steps proved nothing.
#
# What each result decides:
#   verify      PASS => hiding an extension ends with a working device (this round's layer change is correct).
#               FAIL => the mask still lies to the client about a capability; do not read the m_ steps.
#   ref         should LOST at ~20 s: if it survives, the setup changed and everything below is suspect.
#   m_all       ALIVE => one of the eight is the trigger and the next round bisects it (m_fc2, m_bcs, m_suc,
#               m_sample, m_swm). LOST => no extension of that set is the trigger; the switches below are next.
#   m_suc       VK_KHR_shader_subgroup_uniform_control_flow alone - the one name never tested alone.
#   m_swm       both swapchain_maintenance1 names.
#   k_layout    ALIVE => 3.x's image-layout model is what this driver breaks (a DXVK setting, not a layer fix).
#   k_comp      ALIVE => 3.x's shader compiler is (also a DXVK setting; 11_0 alone is worth its own run).
#   k_lat       ALIVE => 3.x's latency sleep is (also a DXVK setting).
#   k_debug     prints the last 120 lines DXVK wrote before the loss, and keeps the tail in the output directory.
#   ctrl262     must be ALIVE with a 2560x1600 swapchain; it is the harness's own check and the reason the DLLs
#               are restored.
#
# Nothing here types, taps or installs. Outside ~/cbt/r115 the writes are Steam's own log, the game's Proton log
# ($HOME/steam-1291340.log), the two DLLs (moved aside and put back) and Steam's restart.
set -u

root=$HOME/cbt/r115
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

# What DXVK 3.1.1 enables here that DXVK 2.6.2 (the game-local DLLs) never did. Measured in round 114 from DXVK's
# own "Enabled extensions" list against DXVK 2.6.2's source. The last five are extensions our vendor WSI layer
# implements itself, so masking them takes the name away but the layer still reports their features as supported
# - the console output of the verify step says so.
mask_all="VK_KHR_shader_float_controls2,VK_KHR_shader_subgroup_uniform_control_flow,VK_EXT_border_color_swizzle,VK_EXT_present_timing,VK_KHR_present_id2,VK_KHR_present_wait2,VK_KHR_swapchain_maintenance1,VK_EXT_swapchain_maintenance1"
mask_suc="VK_KHR_shader_subgroup_uniform_control_flow"
mask_swm="VK_KHR_swapchain_maintenance1,VK_EXT_swapchain_maintenance1"
mask_sample="VK_EXT_sample_locations"
mask_fc2="VK_KHR_shader_float_controls2,VK_KHR_shader_subgroup_uniform_control_flow"
mask_bcs="VK_EXT_border_color_swizzle"

mkdir -p "$out" || exit 1
: >"$summary"

log() { printf '%s %s\n' "$(date +%H:%M:%S)" "$*" | tee -a "$summary"; }
result() { printf 'RESULT %-10s %s\n' "$1" "$2" | tee -a "$summary"; }

ran_game=0
dlls_moved=0
LAST_LOST=0
LAST_DEAD=0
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

# The pinned Vulkan headers the probes build against, as the earlier rounds left them.
need_headers() {
    [ -f "$inc/vulkan/vulkan_core.h" ] && return 0
    local from
    from=$(ls -d "$HOME"/cbt/r*/inc 2>/dev/null | sort -V | tail -1)
    [ -n "$from" ] || { log "STOP: no Vulkan headers in $inc and none in an earlier round's ~/cbt/r*/inc"; return 1; }
    log "copying the Vulkan headers from $from"
    cp -a "$from" "$inc" || { log "STOP: cannot copy the headers"; return 1; }
}

build_paint() {
    [ -f "$root/paint.c" ] || { log "STOP: no paint.c in $root"; return 1; }
    if [ -x "$paint" ] && [ "$paint" -nt "$root/paint.c" ]; then return 0; fi
    log "building the paint probe"
    gcc -O2 -Wall -Wextra -std=gnu11 -I "$inc" -o "$paint" "$root/paint.c" -lX11 >>"$out/build.txt" 2>&1 ||
        { log "STOP: paint did not build, see $out/build.txt"; return 1; }
}

# The mask layer and the probe are probes, not the bundle: both are built here, from the source this round
# commits (linux/vendor-wsi/probes/), against the same pinned Vulkan headers the guest's other probes use.
build_probes() {
    need_headers || return 1
    if [ ! -f "$layer/libVkLayer_xdesx_extmask.so" ] || [ "$layer/extmask-layer.c" -nt "$layer/libVkLayer_xdesx_extmask.so" ]; then
        log "building the extension-mask layer"
        ( cd "$layer" && gcc -std=gnu11 -O2 -Wall -Wextra -Werror -fPIC -fvisibility=hidden -shared \
            -I "$inc" extmask-layer.c -ldl -lpthread -o libVkLayer_xdesx_extmask.so ) >>"$out/build.txt" 2>&1 ||
            { log "STOP: the mask layer did not build, see $out/build.txt"; return 1; }
    fi
    local p
    for p in mask-probe list-extensions sample-locations-probe; do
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
    local names_icd names_layer
    if [ -x "$src/list-extensions" ]; then
        names_icd=$(DISABLE_WSI_LAYER=1 "$src/list-extensions" --names 2>/dev/null | sort)
        names_layer=$("$src/list-extensions" --names 2>/dev/null | sort)
    fi
    {
        echo "date          $(date)"
        echo "host          $(uname -srm)"
        echo "session       DISPLAY=${DISPLAY:-unset} XDESX_VENDOR_VULKAN=${XDESX_VENDOR_VULKAN:-unset}"
        echo "bundle        $(cat /usr/local/bin/xdesx-gpu.id 2>/dev/null)"
        echo "gpu dir       ${XDESX_GPU_DIR:-unset}"
        echo "icd           ${VK_DRIVER_FILES:-unset}"
        echo "layers        VK_LOADER_LAYERS_ENABLE=${VK_LOADER_LAYERS_ENABLE:-unset}"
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
        echo "=== what the vendor stack offers, as a client sees it and as the ICD alone offers it"
        if [ -n "${names_layer:-}" ]; then
            DISABLE_WSI_LAYER=1 "$src/list-extensions" 2>/dev/null | sed -n '1s/^/  layer off  /p'
            "$src/list-extensions" 2>/dev/null | sed -n '1s/^/  layer on   /p'
            echo "  -- the device extensions only the vendor WSI layer adds (it implements them):"
            comm -13 <(printf '%s\n' "$names_icd") <(printf '%s\n' "$names_layer") | sed 's/^/     /'
            echo "  -- the ones DXVK 3.1.1 uses here and DXVK 2.6.2 never did, and who offers them:"
            for e in $(printf '%s,%s' "$mask_all" "$mask_sample" | tr ',' ' '); do
                if printf '%s\n' "$names_layer" | grep -qx "$e"; then
                    if printf '%s\n' "$names_icd" | grep -qx "$e"; then who="icd"; else who="wsi layer only"; fi
                    printf '     %-46s %s\n' "$e" "$who"
                fi
            done
        else
            echo "  (list-extensions not built - run 'desk.sh facts' after a build, see $out/build.txt)"
        fi
        echo
        echo "=== the probes this round runs"
        sha256sum "$layer/libVkLayer_xdesx_extmask.so" "$src/mask-probe" "$src/list-extensions" 2>/dev/null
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

# The layer's own question, without the game: a client that queries every 3.1-only feature struct, then creates a
# device asking for what came back, gets a device - and, with the mask on, reads the masked features as
# unsupported. Three runs: the driver on its own, the mask with the vendor WSI layer (as the game has it), the
# mask with the WSI layer off (which is the only way to see the five extensions the layer implements itself
# disappear completely).
verify() {
    local bin=$src/mask-probe line
    : >"$out/verify.txt"
    run_probe() {
        local label=$1
        shift
        printf '=== %s\n' "$label" >>"$out/verify.txt"
        ( env "$@" timeout 120 "$bin" ) >"$out/verify-$label.txt" 2>&1
        printf 'exit %s\n' "$?" >>"$out/verify-$label.txt"
        grep -v '^library "' "$out/verify-$label.txt" | sed 's/^/  /' >>"$out/verify.txt"
    }
    run_probe plain
    # shellcheck disable=SC2046
    run_probe mask-wsi-on VK_LAYER_PATH="$layer" VK_ADD_LAYER_PATH="$layer" \
        VK_LOADER_LAYERS_ENABLE=VK_LAYER_XDESX_extmask VK_INSTANCE_LAYERS=VK_LAYER_XDESX_extmask \
        XDESX_EXTMASK="$mask_all"
    # shellcheck disable=SC2046
    run_probe mask-wsi-off DISABLE_WSI_LAYER=1 VK_LAYER_PATH="$layer" VK_ADD_LAYER_PATH="$layer" \
        VK_LOADER_LAYERS_ENABLE=VK_LAYER_XDESX_extmask VK_INSTANCE_LAYERS=VK_LAYER_XDESX_extmask \
        XDESX_EXTMASK="$mask_all"
    sed 's/^/    /' "$out/verify.txt" | tee -a "$summary"

    local created hidden
    created=$(grep -l '^vkCreateDevice VK_SUCCESS' "$out"/verify-*.txt 2>/dev/null | wc -l)
    hidden=$(grep -c 'extmask: hiding' "$out/verify-mask-wsi-on.txt" 2>/dev/null || true)
    if [ "$created" = 3 ] && [ "${hidden:-0}" -ge 1 ]; then
        result verify "PASS - a DXVK-shaped client creates a device in all three runs; the mask loaded (see above)"
    elif [ "$created" = 3 ]; then
        result verify "FAIL - a device was created but the mask layer did not load (no 'extmask: hiding' line)"
    else
        result verify "FAIL - device creation did not succeed in all three runs, see $out/verify.txt"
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
    local log_level=info
    case " $* " in *DXVK_LOG_LEVEL=*) log_level='';; esac
    ( env -u DXVK_HUD PROTON_LOG=1 ${log_level:+DXVK_LOG_LEVEL=$log_level} XDESX_GPU_DIAGNOSTICS=1 "$@" \
          nohup "$steam_launcher" >"$out/steam-${step:-steam}.log" 2>&1 & )
    for _ in $(seq 1 60); do pgrep -f steamwebhelper >/dev/null 2>&1 && break; sleep 1; done
    sleep 15
    pgrep -x steam >/dev/null 2>&1 || { log "    Steam is not up"; return 1; }
    log "    Steam is up: PROTON_LOG=1 XDESX_GPU_DIAGNOSTICS=1 ${*:-no variant}"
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
    local start swap='' swap_size='' loss='' dead='' died='' clock_swap='' clock_loss='' pid=0 rss=0 rss_max=0 off=0 delta=''
    local painted='' painted_at='' best=0 best_at='' last_sample=0 samples=0
    local devices versions mask_line enabled=''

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
                # DXVK names the swapchain it really got; that is the one signal both versions print.
                if [ -z "$swap" ] && printf '%s' "$delta" | grep -qa 'Actual swapchain properties'; then
                    swap=$((SECONDS - start))
                    clock_swap=$(date '+%H:%M:%S')
                    swap_size=$(printf '%s' "$delta" | sed -n 's/.*Buffer size: *\([0-9]*x[0-9]*\).*/\1/p' | head -1)
                    painted_at=$((SECONDS - start + 4))
                fi
                if [ -z "$loss" ] && printf '%s' "$delta" | grep -qa 'VK_ERROR_DEVICE_LOST'; then
                    loss=$((SECONDS - start))
                    clock_loss=$(date '+%d %H:%M:%S')
                fi
                if [ -z "$dead" ] && printf '%s' "$delta" | grep -qa 'InitializeEngineGraphics failed'; then
                    dead=$((SECONDS - start))
                fi
                if [ -z "$mask_line" ] && printf '%s' "$delta" | grep -qa 'extmask: hiding'; then
                    mask_line=1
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
                printf '%4ss %s\n' "$t" "$line" >>"$out/$step.paint.txt"
            fi
        fi
        pgrep -f '[T]ownscaper.exe' >/dev/null || { died=$((SECONDS - start)); break; }
        # A lost or a refused device does not come back; the step has its answer, and the log is still there.
        if [ -n "$loss" ] || [ -n "$dead" ]; then break; fi
        rss=$(awk '/^VmRSS:/ {print $2}' "/proc/$pid/status" 2>/dev/null)
        case "${rss:-}" in ''|*[!0-9]*) ;; *) [ "$rss" -gt "$rss_max" ] && rss_max=$rss ;; esac
        sleep 1
    done

    # The context of the loss, before the game's own log grows past it.
    if [ -f "$proton_log" ] && { [ -n "$loss" ] || [ -n "$dead" ] || [ -n "$died" ]; }; then
        tail -c 400000 "$proton_log" | grep -avE '^[0-9.]+:[0-9a-f]+:[0-9a-f]+:trace:' >"$out/$step.tail.txt" 2>/dev/null
    fi

    stop_game
    sleep 2
    log "    the game is ended"

    {
        echo "=== $step: $what"
        echo "swapchain      ${swap:+t=${swap}s}${clock_swap:+ at $clock_swap}${swap_size:+ $swap_size}"
        echo "device lost    ${loss:+t=${loss}s}${clock_loss:+ at $clock_loss}"
        echo "device create  ${dead:+failed at t=${dead}s}"
        echo "exit           ${died:+t=${died}s}"
        echo "mask layer     ${mask_line:+loaded}"
        echo "peak VmRSS     ${rss_max} kB"
        echo "paint          ${painted:-<no window>}"
    } >"$out/$step.txt" 2>&1
    if [ -f "$proton_log" ]; then
        grep -avE '^[0-9.]+:[0-9a-f]+:[0-9a-f]+:trace:' "$proton_log" |
            grep -avE '^context_flags |^(err|warn):threadname' | tail -c 4000000 >"$out/$step.proton.log"
        cp "$player_log" "$out/$step.Player.log" 2>/dev/null
        devices=$(grep -ac 'DD_PLACED device active' "$out/$step.proton.log")
        versions=$(grep -a 'DXVK: v' "$out/$step.proton.log" | sed 's/.*DXVK: //' | sort | uniq -c | sed 's/^ *//')
        {
            echo "dxvk           $(printf '%s' "${versions:-?}" | tr '\n' ' ')"
            echo "devices        $devices (2 = render + Media Foundation)"
            enabled=$(grep -aiE 'Enabled (device )?extensions' -A60 "$out/$step.proton.log" |
                      grep -aoE 'VK_[A-Za-z0-9_]+' | sort -u)
            echo "=== did the mask reach the game? the layer says so itself, and DXVK lists what it enabled:"
            grep -a 'extmask: hiding' "$out/$step.proton.log" | head -2
            printf '%s\n' "${enabled:-<none>}" | tr '\n' ' ' | fold -w 100 | sed 's/^/  /'
            if [ -n "$masked" ]; then
                echo "-- masked names still enabled (0 is what a working mask looks like):"
                for e in $(printf '%s' "$masked" | tr ',' ' '); do
                    printf '     %-52s %s\n' "$e" "$(printf '%s\n' "$enabled" | grep -cx "$e")"
                done
            fi
            echo "=== the driver's own errors"
            grep -aE 'VK_ERROR|err:   (Dxvk|D3D11)' "$out/$step.proton.log" | sort | uniq -c | sort -rn | head -12
            echo "=== the swapchain"
            grep -aE 'Presenter: Actual swapchain|Buffer size:|Image count:|Timing:|Present mode:' \
                "$out/$step.proton.log" | head -8
            echo "=== DXVK's own settings that landed"
            grep -aE 'Binding model|compiler threads|Unified image layouts|Latency|Unknown option' "$out/$step.proton.log" | head -6
            echo "=== Unity's last line"
            tail -2 "$out/$step.Player.log" 2>/dev/null | tr -s ' \r' ' ' | head -2
        } >>"$out/$step.txt" 2>&1
        log "    dxvk: $(printf '%s' "${versions:-?}" | tr '\n' ' ')"
        [ -n "$mask_line" ] && log "    the mask layer reached the game (extmask: hiding ...)"
        rm -f "$proton_log"
    else
        echo "absent: PROTON_LOG did not reach the game" >>"$out/$step.txt"
    fi

    local verdict
    if [ -n "$dead" ]; then
        verdict="DEAD - no Vulkan device: the game could not create one at ${dead}s (not a device loss, one row is a broken mask)"
    elif [ -n "$loss" ]; then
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
        verdict="ALIVE - no device loss in ${game_wait}s, swapchain ${swap_size:-?} (the paint probe found no window)"
    else
        verdict="ALIVE - no device loss in ${game_wait}s and no swapchain either (read the log)"
    fi
    log "    swapchain ${swap:-none}s${swap_size:+ $swap_size}, loss ${loss:-none}s, paint ${best:-n/a}%, peak VmRSS ${rss_max} kB"
    result "$step" "$verdict"
    [ -n "$clock_loss" ] && result "$step" "logcat window: around $clock_loss on the phone's clock"
    LAST_LOST=0
    LAST_DEAD=0
    [ -n "$loss" ] && LAST_LOST=1
    [ -n "$dead" ] && LAST_DEAD=1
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
# layer stays exactly as shipped. It is named in VK_LOADER_LAYERS_ENABLE (the desktop's loader 1.4 ignores
# VK_INSTANCE_LAYERS, and round 114 passed only that, so its steps never showed whether the mask was there) and in
# VK_LAYER_PATH *and* VK_ADD_LAYER_PATH, because Steam's pressure-vessel container captures explicit layers from
# either and then rewrites VK_LAYER_PATH itself.
mask_env() {
    printf '%s\n' VK_LAYER_PATH="$layer" VK_ADD_LAYER_PATH="$layer" \
        VK_LOADER_LAYERS_ENABLE=VK_LAYER_XDESX_extmask VK_INSTANCE_LAYERS=VK_LAYER_XDESX_extmask \
        XDESX_EXTMASK="$1"
}

mask_step() {
    local name=$1 what=$2 names=$3
    masked=$names
    mapfile -t e < <(mask_env "$names")
    run_step "$name" "$what" "${e[@]}"
}

v_ref()      { masked=; run_step ref "DXVK 3.1.1, nothing masked or switched"; }
v_m_all()    { mask_step m_all "masked: all eight extensions DXVK 3.1 uses and 2.6.2 never did" "$mask_all"; }
v_m_suc()    { mask_step m_suc "masked: VK_KHR_shader_subgroup_uniform_control_flow" "$mask_suc"; }
v_m_swm()    { mask_step m_swm "masked: both swapchain_maintenance1 names" "$mask_swm"; }
v_m_sample() { mask_step m_sample "masked: VK_EXT_sample_locations" "$mask_sample"; }
v_m_fc2()    { mask_step m_fc2 "masked: the two new shader-compilation extensions" "$mask_fc2"; }
v_m_bcs()    { mask_step m_bcs "masked: VK_EXT_border_color_swizzle" "$mask_bcs"; }
v_k_layout() { masked=; run_step k_layout "DXVK: dxvk.enableUnifiedImageLayouts = False" \
                   DXVK_CONFIG="dxvk.enableUnifiedImageLayouts = False"; }
v_k_comp()   { masked=; run_step k_comp "DXVK: one compiler thread, feature level 11_0" \
                   DXVK_CONFIG="dxvk.numCompilerThreads = 1;d3d11.maxFeatureLevel = 11_0"; }
v_k_lat()    { masked=; run_step k_lat "DXVK: dxvk.latencySleep = False" \
                   DXVK_CONFIG="dxvk.latencySleep = False"; }
v_k_debug()  { masked=; run_step k_debug "DXVK_LOG_LEVEL=debug, nothing masked or switched" DXVK_LOG_LEVEL=debug; }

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
    if [ "$LAST_LOST" = 1 ] || [ "$LAST_DEAD" = 1 ]; then
        result ctrl262 "HARNESS - the control did not run healthy; the verdicts above are not comparable"
    fi
}

need_display() {
    [ -n "${DISPLAY:-}" ] && return 0
    result "$1" "NO DISPLAY - run this step in the desktop's own terminal (DISPLAY is unset here)"
    return 1
}

vendor_session || echo "not a vendor session (xdesx-gpu-env failed): facts, verify and probe still run" >&2
case "${1:-}" in
    facts)
        build_probes
        facts
        ;;
    verify)
        build_probes || exit 1
        verify
        ;;
    probe)
        build_probes || exit 1
        probe
        ;;
    ref)
        need_display ref && build_paint && take_dlls && v_ref
        ;;
    m_all|m_suc|m_swm|m_sample|m_fc2|m_bcs|k_layout|k_comp|k_lat|k_debug)
        need_display "$1" && build_paint && build_probes && take_dlls && "v_$1"
        ;;
    ctrl262)
        need_display ctrl262 && build_paint && v_ctrl262
        ;;
    all)
        need_display all && build_paint && build_probes && take_dlls || exit 1
        facts
        verify
        v_ref
        if [ "$LAST_DEAD" = 1 ]; then
            log "    ref could not create a device: something outside the round changed, stop here"
        elif [ "$LAST_LOST" = 1 ]; then
            v_m_all
            if [ "$LAST_DEAD" = 1 ]; then
                log "    m_all could not create a device: the mask hides something a client needs, so the rest of the"
                log "    steps would not measure what they say - read m_all's log before running them by hand"
            elif [ "$LAST_LOST" = 0 ]; then
                log "    m_all is not LOST: an extension of the set is the trigger, bisect it next round"
            else
                v_m_suc
                v_m_swm
                v_k_layout
                v_k_comp
                v_k_lat
                v_k_debug
            fi
        else
            log "    ref survived: the setup changed, run the mask and switch steps by hand"
        fi
        v_ctrl262
        ;;
    *)
        echo "usage: $0 facts|verify|probe|ref|m_all|m_suc|m_swm|m_sample|m_fc2|m_bcs|k_layout|k_comp|k_lat|k_debug|ctrl262|all" >&2
        exit 2
        ;;
esac
log "done: $summary"
