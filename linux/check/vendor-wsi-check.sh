#!/bin/bash
# vendor-wsi-check - the must-haves of this area that need no game launch.
#
# Runs in the desktop terminal or over SSH (no window is created). Prints PASS / FAIL / NOTE per line and
# exits non-zero if anything FAILs.
#
# What it answers, and why these are the must-haves: the vendor ICD has to offer what DXVK 3.x requires, the
# layer in front of it must not take a swapchain away, the desk's own verdict function has to classify the
# two failures this stream meets (a refused device and a lost one) correctly, and the game's prefix must
# still be able to write a shader dump. Graphics pipeline libraries are a NOTE, not a FAIL: this driver has
# neither, which is exactly why DXVK 2.7/2.7.1 refuse it (round 120).
set -u

fails=0
pass() { printf 'PASS  %s\n' "$*"; }
fail() { printf 'FAIL  %s\n' "$*"; fails=$((fails + 1)); }
note() { printf 'NOTE  %s\n' "$*"; }

# The desk's verdict function lives in the tree next to this script (check/../vendor-wsi) or, on the phone,
# in the round's own directory. DESK overrides both.
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
steam_dir=${STEAM_DIR:-$HOME/.local/share/Steam}
game_dir=${GAME_DIR:-$steam_dir/steamapps/common/Townscaper}
prefix=${PREFIX:-$steam_dir/steamapps/compatdata/1291340/pfx}
desk=${DESK:-}
if [ -z "$desk" ]; then
    for c in "$here/../vendor-wsi/desk.sh" "$HOME/cbt/r125/desk.sh" "$HOME/cbt/r120/desk.sh"; do
        [ -r "$c" ] && { desk=$c; break; }
    done
fi

# The vendor session this area is about: the bundle's ICD, not Turnip.
if [ -z "${XDESX_GPU_DIR:-}" ] && [ -r /usr/local/bin/xdesx-gpu-env ]; then
    # shellcheck disable=SC1091
    . /usr/local/bin/xdesx-gpu-env >/dev/null 2>&1
fi
# The session names the bundle directory XDESK_GPU_DIR after the rename and XDESX_GPU_DIR before it.
: "${XDESX_GPU_DIR:=${XDESK_GPU_DIR:-}}"
if [ -n "${XDESX_GPU_DIR:-}" ] && [ -r "${XDESX_GPU_DIR}/vendor.json" ]; then
    pass "vendor session: $XDESX_GPU_DIR"
else
    fail "no vendor session (XDESX_GPU_DIR/vendor.json) - run this on the phone, not on a build host"
fi

# vulkaninfo is the guest's own client: no headers, no probe binary. It lists instance and device extensions.
ext=$(DISABLE_WSI_LAYER=1 timeout 60 vulkaninfo 2>/dev/null | grep -oE '\bVK_[A-Za-z0-9_]+' | sort -u)
count=$(printf '%s\n' "$ext" | grep -c '^VK_')
if [ "${count:-0}" -ge 100 ]; then
    pass "the ICD offers $count extension names (instance and device)"
else
    fail "the ICD offers ${count:-0} extension names - the loader or the driver is not the one under test"
fi

# What DXVK 3.x asks for by name; a missing one is a device it will refuse (see dxvk_device_info.cpp).
missing=
for n in VK_KHR_swapchain VK_KHR_maintenance5 VK_KHR_maintenance6 VK_EXT_depth_clip_enable \
         VK_KHR_load_store_op_none VK_EXT_robustness2; do
    printf '%s\n' "$ext" | grep -qx "$n" || missing="$missing $n"
done
if [ -z "$missing" ]; then
    pass "every extension DXVK 3.x requires is present"
else
    fail "the ICD lacks DXVK 3.x requirements:$missing"
fi

if printf '%s\n' "$ext" | grep -qx "VK_KHR_pipeline_library" ||
   printf '%s\n' "$ext" | grep -qx "VK_EXT_graphics_pipeline_library"; then
    note "the driver has graphics pipeline libraries - DXVK 2.7/2.7.1 become usable, re-run the ladder"
else
    note "no graphics pipeline libraries: DXVK 2.7/2.7.1 refuse this device by construction, 3.0+ do not"
fi

# The layer must not take the swapchain away from a client that uses it.
if printf '%s\n' "$ext" | grep -qx "VK_KHR_swapchain"; then
    with=$(XDESX_VENDOR_VULKAN=1 timeout 60 vulkaninfo 2>/dev/null | grep -oE '\bVK_[A-Za-z0-9_]+' | sort -u)
    if printf '%s\n' "$with" | grep -qx "VK_KHR_swapchain"; then
        pass "VK_KHR_swapchain is still advertised with the layer in front of the ICD"
    else
        fail "the layer hides VK_KHR_swapchain"
    fi
else
    note "the ICD alone does not advertise VK_KHR_swapchain - the layer supplies it, so DXVK needs it there"
fi

# Round 125: the layer answers its own presentation extensions, and - when a test build is staged - the
# XDESK_WSI_HIDE_EXT switch takes exactly the group it names away. present-probe --features needs no window.
p=${PRESENT_PROBE:-}
if [ -z "$p" ]; then
    for c in "$here/../vendor-wsi/probes/present-probe" "$HOME/cbt/r125/present-probe"; do
        [ -x "$c" ] && { p=$c; break; }
    done
fi
if [ -n "$p" ] && [ -x "$p" ]; then
    features=$("$p" --features 2>/dev/null | sed -n 's/^feature  *//p' | head -1)
    case "$features" in
        *presentWait=1*presentId2=1*presentWait2=1*swapchainMaintenance1=1*)
            pass "the layer answers its presentation features: $features" ;;
        "") fail "present-probe --features printed no feature line" ;;
        *) note "the layer answers some presentation features as absent: $features" ;;
    esac
    layers=${LAYERS:-$HOME/cbt/r125/layers}
    if [ -f "$layers/xdesx-vendor-wsi.json" ]; then
        hidden=$(env XDESK_GPU_PROBE=1 VK_IMPLICIT_LAYER_PATH="$layers" \
                     VK_DRIVER_FILES="$layers/vendor.json" XDESK_WSI_HIDE_EXT=all \
                     "$p" --features 2>/dev/null | sed -n 's/^feature  *//p' | head -1)
        case "$hidden" in
            *presentId=0*presentWait=0*presentId2=0*presentWait2=0*swapchainMaintenance1=0*presentTiming=0*)
                pass "XDESK_WSI_HIDE_EXT=all answers every presentation feature as absent" ;;
            *) fail "the switch did not hide the features (got: ${hidden:-nothing})" ;;
        esac
    else
        note "no staged test layer at $layers - the XDESK_WSI_HIDE_EXT switch was not exercised"
    fi
else
    note "no present-probe binary (PRESENT_PROBE=..., or build probes/present-probe.c) - features not read"
fi

# The verdict function, against the two shapes this stream actually met (numbers from the round-120 logs).
if [ -r "$desk" ]; then
    # shellcheck disable=SC1090
    . "$desk" >/dev/null 2>&1
    game_wait=${game_wait:-50}
    # shellcheck disable=SC2034
    classify_step 0 2 0 18 0 0 1 khrPipelineLibrary '' 0 2.7 "v2.7" 0
    if [ "$SVERDICT" = NODEV ]; then pass "desk: a refused device is NODEV"; else fail "desk: refused device became $SVERDICT"; fi
    # shellcheck disable=SC2034
    classify_step 0 0 0 0 100 7 0 '' 2560x1600 0 2.6.2 "v2.6.2" 19
    if [ "$SVERDICT" = ALIVE ]; then pass "desk: a painted run is ALIVE"; else fail "desk: painted run became $SVERDICT"; fi
    # shellcheck disable=SC2034
    classify_step 41 0 0 22 0 0 0 '' 2560x1600 0 3.1.1 "v3.1.1-235-gf90f1bf-GE-Proton" 0
    if [ "$SVERDICT" = LOST ]; then pass "desk: a lost device is LOST"; else fail "desk: device loss became $SVERDICT"; fi
    # shellcheck disable=SC2034
    classify_step 0 0 0 0 100 7 0 '' 2560x1600 1 3.0 "v3.1.1-235-gf90f1bf-GE-Proton" 19
    if [ "$SVERDICT" = MISMATCH ]; then pass "desk: a DLL override that did not take is MISMATCH"; else fail "desk: mismatch became $SVERDICT"; fi
else
    note "no desk.sh at $desk - the verdict function was not checked"
fi

# A shader dump is written through str::topath(), i.e. as an NT path: without z: -> / there is nowhere to put it.
if [ -L "$prefix/dosdevices/z:" ]; then
    pass "the prefix maps z: -> $(readlink "$prefix/dosdevices/z:") (shader dumps are writable by DXVK)"
else
    fail "the prefix has no z: drive - DXVK_SHADER_DUMP_PATH cannot name a Unix directory"
fi

# The game directory is the control every desk step is measured against.
if [ -f "$game_dir/d3d11.dll" ] && [ -f "$game_dir/dxgi.dll" ]; then
    note "game directory holds d3d11.dll $(sha256sum "$game_dir/d3d11.dll" | cut -c1-16) / dxgi.dll $(sha256sum "$game_dir/dxgi.dll" | cut -c1-16)"
else
    note "game directory has no d3d11.dll/dxgi.dll pair - nothing to place versions over"
fi

# Rounds 121 and 123's shader instrument: if it is built here, prove it answers on this host with no files at
# all - a static draw with its constant-colour pair, then 300 frames of sampler-heap churn with its heap pair.
# A device that cannot be opened at all is the vendor session's failure and already reported above; the point
# of this step is that the probe's own path (device, pipeline, draw, verdict) works where it will be used.
probe=${SPIRV_RUN:-}
if [ -z "$probe" ]; then
    for c in "$here/../vendor-wsi/probes/spirv-run" "$HOME/cbt/r123/probes/spirv-run" \
             "$HOME/cbt/r121/probes/spirv-run"; do
        [ -x "$c" ] && { probe=$c; break; }
    done
fi
if [ -n "$probe" ] && [ -x "$probe" ]; then
    if "$probe" --selftest --frames 5 --size 320x200 >/dev/null 2>&1; then
        pass "spirv-run answers with its built-in pairs (device, pipeline, draw, sampler-heap churn, verdict)"
    else
        fail "spirv-run --selftest did not pass (exit $?)"
    fi
else
    note "no spirv-run binary (SPIRV_RUN=..., or build probes/spirv-run.c) - shader-level checks skipped"
fi

# Round 126: the validation chain. The desk owns the layer (it installs one manifest on the loader's user
# path and removes it again), so this asks the desk instead of installing anything itself. Only the phone's
# copy can answer - the repo has no unpacked .deb - and a STOP (nothing staged) is a NOTE, not a failure.
vdesk=${VALIDATION_DESK:-}
if [ -z "$vdesk" ]; then
    for c in "$HOME/cbt/r126/desk.sh" "$here/../vendor-wsi/desk-r126.sh"; do
        [ -r "$c" ] && { vdesk=$c; break; }
    done
fi
if [ -n "$vdesk" ] && [ -r "$(dirname "$vdesk")/validation-check.c" ]; then
    vout=$(timeout 120 bash "$vdesk" vvl 2>&1)
    case "$vout" in
        *"RESULT vvl"*"PASS"*) pass "the validation layer names a deliberately wrong client (desk vvl)" ;;
        *"RESULT vvl"*"FAIL"*) fail "the validation chain did not report a deliberately wrong client (desk vvl)" ;;
        *STOP*)                note "the validation chain is not staged here: $(printf '%s\\n' "$vout" | grep -m1 STOP | sed 's/.*STOP[: ]*//')" ;;
        *)                     note "desk vvl printed no verdict" ;;
    esac
else
    note "no round-126 validation desk (VALIDATION_DESK=..., or ~/cbt/r126/desk.sh) - chain not checked"
fi

echo
if [ "$fails" = 0 ]; then echo "all checks passed"; exit 0; fi
echo "$fails check(s) failed"; exit 1
