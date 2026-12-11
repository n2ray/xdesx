#!/bin/bash
# Round 126 - put DXVK 3.x under the Khronos validation layer on the vendor driver.
#
# What is left of the Townscaper device loss after twelve rounds: not an extension (round 114/115 masked the
# whole 3.1-only set, the loss stayed), not 2.7 (it never gets a device - round 120), not the SPIR-V the new
# compiler emits (round 121 ran all 58 of the game's modules, one by one and interleaved, on the vendor
# driver), not the sampler heap (round 123 wrote 32 million entries under load). Every one of those measured
# "the driver survives this", which is what a driver does with a wrong call right up to the moment it does
# not: an API contract violation is undefined behaviour, and the vendor driver's response to it can be a
# lost device 20 s later. Nothing so far has asked a validator whether DXVK's calls are legal.
#
# So this desk runs the same game, same driver, same container, under VK_LAYER_KHRONOS_validation - and the
# control is the version that does not lose the device, so the answer is a difference, not a list:
#
#   v_31      Proton's own DXVK 3.1.1 (the game's two DLLs moved aside), validation: core + synchronization
#   v_262     the game's own DXVK 2.6.2 with the same validation - the control that must stay ALIVE
#   v_turnip  DXVK 3.1.1 under validation on Mesa's Turnip instead of the vendor ICD: anything 3.1.1 does
#             wrong that Turnip tolerates is not the vendor driver being unusually strict
#   compare   the VUID sets of v_31 and v_262: what 3.1.1 does and 2.6.2 does not, plus the tail of the
#             message file (no timestamps, so the last messages are the ones nearest the loss)
#
# The layer is Ubuntu 26.04's vulkan-validationlayers 1.4.341.0-1 (aarch64), unpacked from its .deb into
# $root/vvl - never installed. Its manifest is copied into ~/.local/share/vulkan/explicit_layer.d, which is
# on the loader's path both outside and inside Steam's container (the home is shared), so no VK_LAYER_PATH
# has to survive pressure-vessel: that path is written by the runtime, and a layer that only exists because
# of it would be a layer whose absence the run cannot tell from "nothing to report". VK_INSTANCE_LAYERS
# turns it on for clients that do not ask for a layer - DXVK does not.
#
# Settings go through vk_layer_settings.txt, one directory per step so each step gets its own message file
# (VK_LAYER_SETTINGS_PATH names the directory). Keys are flat and prefixed with the layer's manifest name:
#   khronos_validation.validate_core = true
#   khronos_validation.validate_sync = true
#   khronos_validation.log_filename  = <this step's message file>
# A step whose file is missing or has no "Khronos Validation Layer Active" banner did not reach the layer,
# and is reported NOT REACHED instead of "no VUIDs" - the same lesson round 125 learned with a switch that
# silently never arrived.
#
#   ll|facts        what is staged, which loaders are in play, what the game directory holds
#   vvl             the chain itself: a tiny client that breaks two rules on purpose must be told so by the
#                   layer, through the host loader, through the vendor ICD and through a 1.3.239 loader
#   v_31|v_262      one game run under validation
#   v_31_core       DXVK 3.1.1 with core validation only (no synchronization): if core+sync is too slow to
#                   reach the loss, this separates "the layer hides it" from "the layer is heavy"
#   v_turnip        DXVK 3.1.1 under validation on Turnip
#   compare         the VUID difference between v_31 and v_262
#   ctrl262         put the game's own DLLs back and run them once (ALIVE) - the step that also leaves the
#                   game directory as this run found it
#   all             facts, vvl, v_31, v_turnip, v_262, compare (~15 min, one Steam restart per step)
#
# Nothing is installed system-wide and nothing outside $root and the one manifest in the user's layer
# directory is written; that manifest is removed by the trap, the ctrl262 step and the end of every step
# chain, and the game's two DLLs are restored the same way.
set -u

here=$(cd -- "$(dirname -- "$0")" && pwd)
ROOT=${ROOT:-$here}
export ROOT
: "${OUT:=}"
export OUT
: "${GAME_WAIT:=110}"
export GAME_WAIT

# The proven machinery: take_orig/restore_orig (the DLL pair, hash-checked), start_steam (restarts only when
# the environment changes), run_game (verdicts from the saved log, paint probe, the 40 lines before a loss),
# classify_step and result/log. Sourced, not copied - round 120's desk owns them.
lib=${DESK_LIB:-$here/desk-lib.sh}
if [ ! -r "$lib" ]; then
    echo "no desk library at $lib (it is linux/vendor-wsi/desk.sh from the tree)" >&2
    exit 2
fi
# shellcheck disable=SC1090
. "$lib"

vvl_dir=${VVL:-$root/vvl}
vvl_lib=$vvl_dir/usr/lib/aarch64-linux-gnu/libVkLayer_khronos_validation.so
vvl_pkg_json=$vvl_dir/usr/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json
layer_home=$HOME/.local/share/vulkan/explicit_layer.d
layer_manifest=$layer_home/xdesk-r126-validation.json
check_bin=$root/validation-check
check_src=$here/validation-check.c
vkh=${VKH:-$root/vkh/usr/include}
[ -r "$check_src" ] || check_src=$root/validation-check.c
turnip_dir=$root/turnip

layer_installed=0
layer_dir_made=0
inst_layers=${VK_INSTANCE_LAYERS:+$VK_INSTANCE_LAYERS,}VK_LAYER_KHRONOS_validation

# ---- the layer directory ------------------------------------------------------------------------------
# The manifest is the package's own, with library_path made absolute: inside the container a bare soname
# would be looked up on the runtime's library path, where nothing of ours is.
vvl_install() {
    [ -f "$vvl_lib" ] || { log "STOP: no $vvl_lib - unpack the .deb first (README, round 126)"; return 1; }
    [ -f "$vvl_pkg_json" ] || { log "STOP: no $vvl_pkg_json in the unpacked package"; return 1; }
    if [ ! -d "$layer_home" ]; then
        mkdir -p "$layer_home" || { log "STOP: cannot create $layer_home"; return 1; }
        layer_dir_made=1
    fi
    sed -e "s|\"library_path\": *\"[^\"]*\"|\"library_path\": \"$vvl_lib\"|" "$vvl_pkg_json" >"$layer_manifest" ||
        { log "STOP: cannot write $layer_manifest"; return 1; }
    layer_installed=1
    log "    validation layer on the loader's user path: $layer_manifest"
}

# Silent, like restore_orig: the trap must not print over run.log's last line.
vvl_uninstall() {
    [ "$layer_installed" = 1 ] || return 0
    rm -f "$layer_manifest"
    layer_installed=0
    if [ "$layer_dir_made" = 1 ]; then
        rmdir "$layer_home" 2>/dev/null || true
        layer_dir_made=0
    fi
    return 0
}

# Turnip: the host's own ICD json, copied into $root so the path is one the container can see (the home is
# shared; /usr/share/vulkan/icd.d inside the runtime is the runtime's, and it has no Mesa driver of its own).
turnip_icd() {
    local src=/usr/share/vulkan/icd.d/freedreno_icd.json d=$turnip_dir/freedreno.json
    [ -f "$d" ] && return 0
    [ -f "$src" ] || { log "STOP: no $src - this guest has no Turnip"; return 1; }
    mkdir -p "$turnip_dir" || return 1
    cp -f "$src" "$d" || return 1
    log "    Turnip ICD for this run: $d"
}
# One settings directory per step: the message file has to be this step's own, and VK_LAYER_SETTINGS_PATH
# names a directory (the layer appends vk_layer_settings.txt) or the file itself.
vvl_settings() {
    local step=$1
    local mode=${2:-sync}
    local d=$out/vvl-$step
    mkdir -p "$d" || return 1
    {
        echo "# round 126 step $step: $([ "$mode" = core ] && echo 'core validation only' || echo 'core and synchronization validation')"
        echo "khronos_validation.validate_core = true"
        [ "$mode" = core ] || echo "khronos_validation.validate_sync = true"
        echo "khronos_validation.report_flags = error,warn,info"
        echo "khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG,VK_DBG_LAYER_ACTION_CALLBACK"
        echo "khronos_validation.log_filename = $out/$step.vvl.log"
    } >"$d/vk_layer_settings.txt" || return 1
    echo "$d"
}

# Every message the layer can name: a validation error carries a VUID, and synchronization validation names
# its hazards SYNC-HAZARD-... instead, so both have to be counted or the round would silently ignore the half
# of its own configuration that is not a VUID.
vvl_names() {
    grep -aoE 'VUID-[A-Za-z0-9_-]*|SYNC-[A-Z][A-Z-]*' "$1" 2>/dev/null
}

# ---- what the layer said -------------------------------------------------------------------------------
# A step is only a measurement if the layer was in the process. The banner is the layer's own line at
# instance creation; the "Current Enables" line names the features it actually turned on, which is the only
# proof that synchronization validation is on rather than merely asked for.
vvl_report() {
    local step=$1
    local log=$out/$step.vvl.log
    local active=0
    [ -s "$log" ] && active=$(grep -ac 'Khronos Validation Layer Active' "$log" 2>/dev/null || true)
    {
        echo "=== the validation layer in $step"
        if [ ! -s "$log" ]; then
            echo "  no message file at $log: the layer never ran in this process"
        else
            echo "  file        $log ($(stat -c %s "$log") bytes)"
            echo "  banner      $active 'Khronos Validation Layer Active' line(s)"
            echo "  enables     $(sed -n 's/.*Current Enables: *//p' "$log" | sort -u | head -2 | tr '\n' ' ')"
            echo "  disables    $(sed -n 's/.*Current Disables: *//p' "$log" | sort -u | head -2 | tr '\n' ' ')"
            echo "  messages    $(grep -ac 'Validation Error' "$log" || true) error(s), $(grep -ac 'Validation Warning' "$log" || true) warning(s)"
            echo
            echo "=== what the layer named, by count (VUIDs and synchronization hazards)"
            vvl_names "$log" | sort | uniq -c | sort -rn | head -30
            echo
            echo "=== the last 25 messages (no timestamps: the tail is what is nearest the loss)"
            grep -a '^Validation' "$log" 2>/dev/null | tail -25
            echo
            echo "=== the last 40 raw lines"
            tail -40 "$log" 2>/dev/null
        fi
    } >"$out/$step.vvl.txt" 2>&1
    sed 's/^/    /' "$out/$step.vvl.txt" | head -30 | tee -a "$summary"
    if [ "$active" -gt 0 ]; then
        result "$step.vvl" "$out/$step.vvl.txt"
    else
        result "$step.vvl" "the layer did not run: no banner in $log"
        result "$step" "NOT REACHED - no validation banner: the layer did not load in the game's process, this step measured nothing"
    fi
}

# ---- the steps -----------------------------------------------------------------------------------------
ll() {
    local host_so
    host_so=$(readlink -f "$(ldconfig -p 2>/dev/null | awk '/libvulkan\.so\.1 \(/{print $NF; exit}')" 2>/dev/null)
    {
        echo "=== the validation layer"
        echo "  library  $vvl_lib$( [ -f "$vvl_lib" ] && echo " ($(stat -c %s "$vvl_lib") bytes, $(sha256 "$vvl_lib" | cut -c1-16))")"
        echo "  manifest $vvl_pkg_json$( [ -f "$vvl_pkg_json" ] || echo ' - missing')"
        echo "  user     $layer_manifest$( [ -f "$layer_manifest" ] && echo ' (installed now)' || echo ' (not installed)')"
        echo "  needs    $(objdump -T "$vvl_lib" 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1) and $(objdump -T "$vvl_lib" 2>/dev/null | grep -o 'GLIBCXX_[0-9.]*' | sort -uV | tail -1)"
        echo
        echo "=== the loaders in play"
        echo "  host     ${host_so##*.so.}"
        echo "  runtime  $(ls "$steam_dir"/steamapps/common/SteamLinuxRuntime_4-arm64/steamrt4_platform_*/files/lib/aarch64-linux-gnu/libvulkan.so.1.* 2>/dev/null | sed 's/.*libvulkan\.so\.//' | sort -uV | tail -1) (SteamLinuxRuntime_4-arm64, the loader the game gets)"
        echo "  staged   $(ls "$root"/ldr1239/root/usr/lib/aarch64-linux-gnu/libvulkan.so.1.* 2>/dev/null | sed 's/.*libvulkan\.so\.//' | sort -uV | tail -1) (a second loader, to test the layer against an older one)"
        echo
        echo "=== the game directory"
        for f in d3d11.dll dxgi.dll; do
            if [ -f "$game_dir/$f" ]; then printf '  %-10s %s\n' "$f" "$(sha256 "$game_dir/$f")"
            else printf '  %-10s absent\n' "$f"; fi
        done
        echo "  (858d1a84.../67d7ca4a... = the game's own DXVK 2.6.2, what this run must leave behind)"
        echo
        echo "=== Turnip, for v_turnip"
        echo "  icd      $turnip_dir/freedreno.json$( [ -f "$turnip_dir/freedreno.json" ] || echo ' - missing')"
    } >"$out/ll.txt" 2>&1
    sed 's/^/    /' "$out/ll.txt" | tee -a "$summary"
    result ll "$out/ll.txt"
}

facts() {
    {
        echo "date        $(date)"
        echo "host        $(uname -srm)"
        echo "session     DISPLAY=${DISPLAY:-unset} XDESX_VENDOR_VULKAN=${XDESX_VENDOR_VULKAN:-unset}"
        echo "gpu dir     ${XDESX_GPU_DIR:-unset}"
        echo "icd         ${VK_DRIVER_FILES:-unset}"
        echo "layers env  VK_INSTANCE_LAYERS=${VK_INSTANCE_LAYERS:-unset} VK_LAYER_PATH=${VK_LAYER_PATH:-unset} VK_ADD_LAYER_PATH=${VK_ADD_LAYER_PATH:-unset}"
        echo "screen      $(xdpyinfo 2>/dev/null | sed -n 's/^  dimensions: *\([0-9]*x[0-9]*\).*/\1/p' | head -1)"
        echo "proton      $(cat "$proton/files/lib/wine/dxvk/version" 2>/dev/null)"
        echo "proton dll  $(sha256 "$proton/files/lib/wine/dxvk/i386-windows/d3d11.dll" | cut -c1-16)"
        echo "game wait   ${game_wait}s per step"
        echo
        echo "=== the validation layer this round adds"
        echo "  package  vulkan-validationlayers 1.4.341.0-1 (Ubuntu 26.04 aarch64), unpacked into $vvl_dir"
        echo "  library  $([ -f "$vvl_lib" ] && echo "$(sha256 "$vvl_lib" | cut -c1-16) / $(stat -c %s "$vvl_lib") bytes" || echo 'missing')"
        echo "  needs    $(objdump -T "$vvl_lib" 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1) / $(objdump -T "$vvl_lib" 2>/dev/null | grep -o 'GLIBCXX_[0-9.]*' | sort -uV | tail -1)"
        echo "  runtime  libc $(strings -a "$steam_dir"/steamapps/common/SteamLinuxRuntime_4-arm64/steamrt4_platform_*/files/lib/aarch64-linux-gnu/libc.so.6 2>/dev/null | sed -n 's/.*release version \([0-9][0-9.]*[0-9]\).*/\1/p' | head -1), libstdc++ $(ls "$steam_dir"/steamapps/common/SteamLinuxRuntime_4-arm64/steamrt4_platform_*/files/lib/aarch64-linux-gnu/libstdc++.so.6.* 2>/dev/null | sed 's/.*libstdc++\.so\.//' | sort -uV | tail -1)"
        echo
        echo "=== the game directory, as this run found it"
        for f in d3d11.dll dxgi.dll; do
            if [ -f "$game_dir/$f" ]; then printf '  %-10s %s\n' "$f" "$(sha256 "$game_dir/$f")"
            else printf '  %-10s absent\n' "$f"; fi
        done
    } >"$out/facts.txt" 2>&1
    sed 's/^/    /' "$out/facts.txt" | tee -a "$summary"
    result facts "$out/facts.txt"
}

# The instrument, before any game runs: a client that breaks two rules on purpose must hear about it. Three
# ways, because three things could be wrong - the layer, the ICD, or the loader version.
build_check() {
    [ -x "$check_bin" ] && [ "$check_bin" -nt "$check_src" ] && return 0
    [ -r "$check_src" ] || { log "STOP: no $check_src"; return 1; }
    [ -r "$vkh/vulkan/vulkan.h" ] || { log "STOP: no Vulkan headers under $vkh (VKH=...)"; return 1; }
    log "    building validation-check"
    gcc -O2 -Wall -Wextra -I "$vkh" -o "$check_bin" "$check_src" -ldl >>"$out/build.txt" 2>&1 ||
        { log "STOP: validation-check did not build, see $out/build.txt"; return 1; }
}

# $1 name, $2 loader description, rest: environment for the client.
check_run() {
    local name=$1 what=$2 row rc vuid
    shift 2
    env VK_INSTANCE_LAYERS="$inst_layers" "$@" "$check_bin" >"$out/$name.txt" 2>&1
    rc=$?
    vuid=$(sed -n 's/^messages .*, \([0-9]*\) with a VUID.*/\1/p' "$out/$name.txt" | tail -1)
    row=$(printf '%-14s %-38s exit %-3s VUIDs %-3s %s' "$name" "$what" "$rc" "${vuid:-?}" \
          "$(sed -n 's/^device  *//p' "$out/$name.txt" | head -1)")
    printf '%s\n' "$row"
    [ "$rc" = 0 ] && [ "${vuid:-0}" -gt 0 ]
}

v_vvl() {
    build_check || { result vvl "STOP - the client did not build"; return 0; }
    vvl_install || { result vvl "STOP - the validation layer is not reachable"; return 0; }
    local ok=0 tries=0 rt dcont rc vuid
    {
        echo "=== the validation chain, on a client that breaks two rules on purpose"
        echo "    (vkCreateBuffer with usage 0 and a sampler with minLod > maxLod: core validation must name both)"
        echo
    } >"$out/vvl.txt"
    # 1. the host loader, Mesa's software driver: this answers for the loader and the layer only.
    tries=$((tries + 1))
    check_run host-lavapipe "host loader, lavapipe" \
        VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json >>"$out/vvl.txt" 2>&1 && ok=$((ok + 1))
    # 2. the vendor ICD, which is what the game uses.
    vendor_session || true
    tries=$((tries + 1))
    check_run host-vendor "host loader, the vendor ICD" >>"$out/vvl.txt" 2>&1 && ok=$((ok + 1))
    # 3. an older loader, in case a container is on one: the layer must load there too.
    if [ -f "$root/ldr1239/root/usr/lib/aarch64-linux-gnu/libvulkan.so.1" ]; then
        tries=$((tries + 1))
        check_run ldr1239 "loader 1.3.239, lavapipe" \
            LD_LIBRARY_PATH="$root/ldr1239/root/usr/lib/aarch64-linux-gnu" \
            VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json >>"$out/vvl.txt" 2>&1 && ok=$((ok + 1))
    else
        echo "ldr1239        not staged: that loader was not tested" >>"$out/vvl.txt"
    fi
    # 4. inside Steam's own pressure-vessel container. This is the only way to ask about the loader the game
    # actually gets (1.4.309, which aborts on the host), and it is where VK_LAYER_PATH is rewritten by the
    # runtime - so it is also the check that the user-path manifest, not the variable, is what makes the layer
    # reachable in there.
    rt=$steam_dir/steamapps/common/SteamLinuxRuntime_4-arm64/run
    if [ -x "$rt" ] && dcont=$(vvl_settings container sync); then
        tries=$((tries + 1))
        ( cd "$(dirname "$rt")" && timeout 300 ./run --batch -- env \
              VK_INSTANCE_LAYERS="$inst_layers" VK_LAYER_SETTINGS_PATH="$dcont" \
              "$check_bin" ) >"$out/container.txt" 2>&1
        rc=$?
        vuid=$(sed -n 's/^messages .*, \([0-9]*\) with a VUID.*/\1/p' "$out/container.txt" | tail -1)
        printf '%-14s %-38s exit %-3s VUIDs %-3s %s\n' container "inside SteamLinuxRuntime_4, vendor ICD" \
            "$rc" "${vuid:-?}" "$(sed -n 's/^device  *//p' "$out/container.txt" | head -1)" >>"$out/vvl.txt"
        printf '%-14s the runtime rewrote: %s\n' "" \
            "$(sed -n 's/^env  *//p' "$out/container.txt" | head -1 | grep -o 'VK_LAYER_PATH=[^ ]*')" >>"$out/vvl.txt"
        [ "$rc" = 0 ] && [ "${vuid:-0}" -gt 0 ] && ok=$((ok + 1))
    else
        echo "container      no SteamLinuxRuntime_4 entry point at $rt - the container was not tested" >>"$out/vvl.txt"
    fi
    sed 's/^/    /' "$out/vvl.txt" | tee -a "$summary"
    if [ "$ok" = "$tries" ]; then
        result vvl "PASS - the layer names a deliberately wrong client on all $tries chains"
    else
        result vvl "FAIL - $ok of $tries chains reported the VUID (see $out/vvl.txt)"
    fi
}

# One game run under the layer. $1 step, $2 description (rest of the words), $3 core|sync.
run_validated() {
    local step=$1 what=$2 mode=$3
    local d
    need_display "$step" || return 0
    vvl_install || { result "$step" "STOP - the validation layer is not reachable"; return 0; }
    d=$(vvl_settings "$step" "$mode") || { result "$step" "STOP - cannot write the layer settings"; return 0; }
    run_step "$step" "$what" VK_INSTANCE_LAYERS="$inst_layers" VK_LAYER_SETTINGS_PATH="$d"
    vvl_report "$step"
}

v_31() {
    take_orig || { result v_31 "STOP - the game directory is not in the state this run expects"; return 0; }
    run_validated v_31 "Proton's own DXVK 3.1.1, validation core + synchronization" sync
}

v_31_core() {
    take_orig || { result v_31_core "STOP - the game directory is not in the state this run expects"; return 0; }
    run_validated v_31_core "Proton's own DXVK 3.1.1, validation core only (no synchronization)" core
}

# The game's own pair back in place, same layer: whatever 3.1.1 does and this does not is the difference
# this round is about. Also the step that leaves the game directory as it was found.
v_262() {
    restore_orig || { result v_262 "STOP - the game's own DLLs are not in $root/orig"; return 0; }
    # The control only says something if the pair it runs really is the pair the game shipped with.
    local f h want missing=0
    for f in d3d11.dll dxgi.dll; do
        want=$orig_dxgi
        [ "$f" = d3d11.dll ] && want=$orig_d3d11
        h=$(sha256 "$game_dir/$f")
        if [ "$h" != "$want" ]; then
            log "    the game directory holds $f ${h:-nothing}, not the 2.6.2 pair"
            missing=1
        fi
    done
    [ "$missing" = 1 ] && { result v_262 "STOP - the game directory is not holding its own DXVK 2.6.2, so this is not a control"; return 0; }
    log "    the game's own DXVK 2.6.2 is back in place"
    WANT_VERSION=2.6.2
    run_validated v_262 "the game's own DXVK 2.6.2, validation core + synchronization (the control)" sync
}

# Can this ICD be used inside Steam's container at all? The json can live in the home (which the container
# shares), but the driver it names has to exist in the runtime: pressure-vessel captures the drivers of the
# host's own ICD directories, not an ICD of ours. Asking costs a few seconds; a game launch costs a minute and
# would report only "no adapter".
container_icd_ok() {
    local icd=$1 rt=$steam_dir/steamapps/common/SteamLinuxRuntime_4-arm64/run
    [ -x "$rt" ] && [ -n "$icd" ] && [ -x "$check_bin" ] || return 1
    ( cd "$(dirname "$rt")" && timeout 180 ./run --batch -- env VK_DRIVER_FILES="$icd" "$check_bin" ) 2>&1 |
        grep -q '^device '
}

# DXVK 3.1.1 under validation on Turnip: same API usage, a different driver. Needs the session's Turnip ICD
# reachable from inside the container - the ICD is a small json in $turnip_dir naming the host's Mesa driver,
# which is how the vendor bundle is captured too.
v_turnip() {
    turnip_icd || { result v_turnip "STOP - no Turnip ICD on this guest"; return 0; }
    need_display v_turnip || return 0
    build_paint || return 0
    build_check || { result v_turnip "STOP - the client did not build, so Turnip could not be asked"; return 0; }
    if ! container_icd_ok "$turnip_dir/freedreno.json"; then
        result v_turnip "SKIPPED - Mesa's Vulkan driver is not in Steam's container ($(sed -n 's/"library_path": *"\([^"]*\)".*/\1/p' "$turnip_dir/freedreno.json") is a host library, and pressure-vessel only captures the drivers of the host's own ICD directories), so DXVK could not run on Turnip there"
        return 0
    fi
    take_orig || { result v_turnip "STOP - the game directory is not in the state this run expects"; return 0; }
    vvl_install || { result v_turnip "STOP - the validation layer is not reachable"; return 0; }
    local d
    d=$(vvl_settings v_turnip sync) || { result v_turnip "STOP - cannot write the layer settings"; return 0; }
    # VK_DRIVER_FILES is what the vendor WSI layer's manifest keys on, so naming Turnip also takes that layer
    # out of the chain: this step measures DXVK against Mesa, not against our presentation layer.
    run_step v_turnip "DXVK 3.1.1 on Turnip, validation core + synchronization" \
        VK_INSTANCE_LAYERS="$inst_layers" VK_LAYER_SETTINGS_PATH="$d" \
        VK_DRIVER_FILES="$turnip_dir/freedreno.json"
    vvl_report v_turnip
}

# The difference, which is the answer this round can give: VUIDs in 3.1.1 that 2.6.2 does not produce.
v_compare() {
    local a=$out/v_31.vvl.log b=$out/v_262.vvl.log
    local have_a=0 have_b=0
    [ -s "$a" ] && have_a=1
    [ -s "$b" ] && have_b=1
    {
        echo "=== what 3.1.1 is told about, and 2.6.2 is not (VUIDs and synchronization hazards)"
        if [ "$have_a" = 0 ] || [ "$have_b" = 0 ]; then
            echo "  cannot compare: $( [ "$have_a" = 0 ] && echo 'v_31 has no message file' )$( [ "$have_b" = 0 ] && echo ' v_262 has no message file' )"
        else
            vvl_names "$a" | sort | uniq -c | awk '{print $2"\t"$1}' >"$out/v_31.vuids"
            vvl_names "$b" | sort | uniq -c | awk '{print $2"\t"$1}' >"$out/v_262.vuids"
            cut -f1 "$out/v_31.vuids" | sort -u >"$out/v_31.names"
            cut -f1 "$out/v_262.vuids" | sort -u >"$out/v_262.names"
            comm -23 "$out/v_31.names" "$out/v_262.names" >"$out/only_31.names"
            comm -13 "$out/v_31.names" "$out/v_262.names" >"$out/only_262.names"
            echo "  3.1.1: $(wc -l <"$out/v_31.names") distinct name(s), 2.6.2: $(wc -l <"$out/v_262.names")"
            echo
            if [ -s "$out/only_31.names" ]; then
                echo "  only 3.1.1 ($(wc -l <"$out/only_31.names")):"
                while read -r v; do
                    printf '    %-52s %5s x  %s\n' "$v" "$(awk -v n="$v" '$1==n{print $2}' "$out/v_31.vuids")" \
                        "$(grep -a -m1 -A1 "$v" "$a" | tail -1 | cut -c1-120)"
                done <"$out/only_31.names"
            else
                echo "  only 3.1.1: none - the two versions break the same rules"
            fi
            echo
            if [ -s "$out/only_262.names" ]; then
                echo "  only 2.6.2 ($(wc -l <"$out/only_262.names")):"
                sed 's/^/    /' "$out/only_262.names"
            fi
        fi
    } >"$out/compare.txt" 2>&1
    sed 's/^/    /' "$out/compare.txt" | tee -a "$summary"
    result compare "$out/compare.txt"
}

cleanup() {
    local rc=$?
    [ "$ran_game" = 1 ] && stop_game
    if [ "$took" = 1 ]; then
        if restore_orig; then printf 'the game directory holds its own DLLs again\n' >>"$out/trap.txt"
        else printf 'STOP: could not put the original DLLs back, they are in %s/orig\n' "$root" >>"$out/trap.txt"; fi
    fi
    vvl_uninstall
    return $rc
}

# Sourcing this file is for tests: helpers only, no dispatch and no trap.
if [ "${BASH_SOURCE[0]}" != "$0" ]; then return 0 2>/dev/null || exit 0; fi

mkdir -p "$out" || exit 1
: >"$summary"
trap cleanup EXIT INT TERM HUP

vendor_session || echo "not a vendor session (xdesx-gpu-env failed): facts, ll and vvl still run" >&2
case "${1:-}" in
    ll)      ll ;;
    facts)   facts ;;
    vvl)     v_vvl ;;
    v_31)    need_display v_31 && build_paint && v_31 ;;
    v_31_core) need_display v_31_core && build_paint && v_31_core ;;
    v_262)   need_display v_262 && build_paint && v_262 ;;
    v_turnip) v_turnip ;;
    compare) v_compare ;;
    ctrl262) need_display ctrl262 && build_paint && take_orig && v_262 ;;
    all)
        need_display all && build_paint || exit 1
        facts
        v_vvl
        v_31
        v_turnip
        v_262
        v_compare
        ;;
    *)
        echo "usage: $0 ll|facts|vvl|v_31|v_31_core|v_262|v_turnip|compare|ctrl262|all" >&2
        exit 2
        ;;
esac
log "done: $summary"
echo done
