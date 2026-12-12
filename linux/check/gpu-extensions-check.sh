#!/bin/bash
# What this session's GPU driver offers a game, against what games ask of it: the extension matrix the 1.0 audit found
# missing (round 113, section 4.1 - nothing in the tree named a single extension a game needs). Run it in the desktop's
# terminal, where the session's environment selects the driver, or over SSH, where it reads whichever ICD that
# environment names: one seat can read both kinds of session.
#
# Every row is one thing a game needs, and the group is what happens without it:
#   b) it cannot start, or loses its presentation: DXVK 2.x, VKD3D-Proton 2.x and Proton's presentation refuse such a
#      driver outright, or quietly drop the draws it cannot make.
#   c) it runs, but slower or with a visible difference; the row says which.
#   d) optional in the strict sense: no game needs it to run. Named so that a missing one is never mistaken for the
#      cause of something else.
#   e) the GL side: the version zink gives a native GL program, which is what Chrome, Firefox and GL games are drawn by.
#
# A row missing from b) is a FAIL, from c) and d) a NOTE: without that, a driver one extension short of a game would
# read exactly like a driver with what it needs. Two rows are true of one driver and not the other - the vendor ICD has
# no graphics_pipeline_library, no memory_budget and no dma-buf; Turnip has no AHardwareBuffer extension - and the row's
# own text says what that costs in the session it is missing from.
#
# It installs nothing, changes nothing and opens no window.
# --desktop-only checks presentation and zink without requiring a D3D translation layer.
set -u
[ "${1:-}" != --desktop-only ] || XDESK_CHECK_GATE=1

work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-gpu-extensions.XXXXXX")
failures=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }
unmet() { if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else note "$*"; fi; }
need() { command -v "$1" >/dev/null 2>&1 && return 0; unmet "$2"; return 1; }
evidence() { sed -e 's/^/     /' "$@"; }
trap 'rm -rf "$work"' EXIT

icd=${VK_DRIVER_FILES:-${VK_ICD_FILENAMES:-}}

# Which driver this is: the renderer string zink is running on, the same answer linux/check/display-check.sh reads. It
# is also what says, at the end, which kind of session was not read - an SSH seat may name either ICD in its
# environment, so the variable that selects the session in the desktop is not the answer here.
gl=""; gles=""; renderer=""
if command -v eglinfo >/dev/null 2>&1; then
    platform=surfaceless
    [ -n "${DISPLAY:-}" ] && platform=x11   # both platforms are the same driver behind zink
    eglinfo -B -p "$platform" >"$work/eglinfo.txt" 2>/dev/null
    gl=$(sed -n 's/^OpenGL core profile version: //p' "$work/eglinfo.txt" | head -1)
    renderer=$(sed -n 's/^OpenGL core profile renderer: //p' "$work/eglinfo.txt" | head -1)
    gles=$(sed -n 's/^OpenGL ES profile version: //p' "$work/eglinfo.txt" | head -1)
fi
case "$renderer" in
    *QUALCOMM_PROPRIETARY*) driver_read="vendor (Qualcomm proprietary)" ;;
    *MESA_TURNIP*)          driver_read="Turnip (Mesa's freedreno)" ;;
    "")                     driver_read="" ;;
    *)                      driver_read="$renderer" ;;
esac

echo "XDesk GPU extensions check - driver: ${driver_read:-not named by any renderer}, ICD: ${icd:-what the loader picks by itself}"

# ---- what the driver says ------------------------------------------------------------------------------------------
if ! need vulkaninfo "vulkaninfo is missing (vulkan-tools, an image package: 1.0 does not ship a phone without it)"; then
    echo "Stopped: nothing to read."
    exit "$failures"
fi
# The full text output, because only it lists the device extensions. Its stderr carries the Bionic libraries it cannot
# find and a DISPLAY it does not have; neither is an answer about this driver.
vulkaninfo --text >"$work/vulkaninfo.txt" 2>"$work/vulkaninfo.err"

device=$(sed -n 's/^\tdeviceName *= //p' "$work/vulkaninfo.txt" | head -1)
api=$(sed -n 's/^\tapiVersion *= //p' "$work/vulkaninfo.txt" | head -1)
driver=$(sed -n 's/^\tdriverName *= //p' "$work/vulkaninfo.txt" | head -1)
# The device's own list: from the "Device Extensions: count" line to the end. The instance's list above it and the
# layers' own lists are not the driver's answer - mixing them in would hide a missing device extension.
awk '/^Device Extensions: count = /{f=1; next} f && /^\tVK_[A-Za-z0-9_]+ *: extension revision/ {print $1}' \
    "$work/vulkaninfo.txt" >"$work/extensions.txt"
count=$(grep -c . "$work/extensions.txt")

echo "device: ${device:-(none read)}, ${driver:-(no driverName)}"
echo "api: ${api:-(none read)}, ${count} device extensions"

if [ "$count" -eq 0 ]; then
    stderr_lines=$(grep -c . "$work/vulkaninfo.err")
    unmet "no device extension list in vulkaninfo's output: the driver was not read (vulkaninfo wrote $stderr_lines line(s) to stderr; run it by hand to see them)"
    echo "Stopped: nothing to compare."
    exit "$failures"
fi
has() { grep -qx "$1" "$work/extensions.txt"; }

# check <must|should|note> <name> <what it buys today> <what is lost without it>
check() {
    local group=$1 name=$2 with=$3 without=$4
    if has "$name"; then
        pass "$(printf '%-42s %s' "$name" "$with")"
    elif [ "$group" = must ]; then
        fail "$(printf '%-42s %s' "$name" "$without")"
    else
        note "$(printf '%-42s %s' "$name" "$without")"
    fi
}

if [ "${1:-}" = --desktop-only ]; then
    check must VK_KHR_swapchain "desktop presentation" "cannot present Vulkan windows"
    if [ -n "$gl" ] && [[ "$renderer" == *zink* ]]; then
        pass "OpenGL $gl on $renderer"
    else
        fail "expected a zink OpenGL context, got ${renderer:-no renderer} ${gl:-no GL version}"
    fi
    exit "$failures"
fi

# ---- b) Vulkan 1.3 and the extensions DXVK and VKD3D-Proton cannot run without -------------------------------------
echo
echo "b) what DXVK 2.x and VKD3D-Proton 2.x cannot start without"
case "$api" in
    1.[3-9].*) pass "$(printf '%-42s %s' "apiVersion ${api%% *} (1.3 or newer)" "DXVK 2.x and VKD3D-Proton 2.x need Vulkan 1.3")" ;;
    "")        unmet "b) the device's apiVersion was not read: whether the driver is new enough is unknown" ;;
    *)         fail "$(printf '%-42s %s' "apiVersion ${api%% *}" "older than 1.3: DXVK 2.x and VKD3D-Proton 2.x refuse this driver")" ;;
esac
check must VK_KHR_swapchain \
    "presenting: every frame goes through it" \
    "no presentation: a game's window stays black"
check must VK_KHR_dynamic_rendering \
    "DXVK 2.x and VKD3D-Proton's render path (Vulkan 1.3 core)" \
    "DXVK 2.x and VKD3D-Proton refuse to start"
check must VK_KHR_synchronization2 \
    "barriers and image layouts in one call (Vulkan 1.3 core)" \
    "DXVK 2.x refuses to start"
check must VK_KHR_timeline_semaphore \
    "queue ordering across submissions" \
    "VKD3D-Proton refuses; DXVK 2.4's own queues need it"
check must VK_EXT_descriptor_indexing \
    "bindless descriptors, D3D12's resource model" \
    "DXVK and VKD3D-Proton refuse to start"
check must VK_KHR_buffer_device_address \
    "resource pointers, as D3D12 shaders index them" \
    "VKD3D-Proton refuses to start"
check must VK_EXT_robustness2 \
    "null descriptors: D3D binds nothing where a game leaves a slot empty" \
    "DXVK 2.x and VKD3D-Proton refuse to start"
check must VK_KHR_create_renderpass2 \
    "the render pass model D3D12 maps to" \
    "VKD3D-Proton refuses to start"
check must VK_KHR_copy_commands2 \
    "resource copies as D3D12 issues them" \
    "VKD3D-Proton refuses to start"
check must VK_EXT_vertex_attribute_divisor \
    "per-instance attribute rates" \
    "instanced draws are wrong: geometry in the wrong place"
check must VK_EXT_transform_feedback \
    "D3D9/D3D11 stream output" \
    "those draws are dropped: geometry disappears in the titles that use it"
check must VK_KHR_maintenance1 \
    "image view formats and array views D3D allows" \
    "DXVK's view shapes are refused: black or broken textures"

# ---- c) there, and what its absence costs --------------------------------------------------------------------------
echo
echo "c) present, or the difference it makes (a game starts either way)"
check should VK_EXT_custom_border_color \
    "the border colour D3D9/10 samplers ask for" \
    "the fallback ignores it: a black edge on some D3D9/10 titles"
check should VK_EXT_graphics_pipeline_library \
    "pipelines compiled in pieces and in parallel (DXVK 2.3+, VKD3D-Proton); with it VK_KHR_pipeline_library" \
    "every pipeline is compiled whole at its first use: the stalls at level load (the vendor ICD offers neither)"
check should VK_EXT_memory_budget \
    "the memory budget DXVK evicts textures by" \
    "DXVK guesses its budget: thrashing on big textures (the vendor ICD offers none)"
check should VK_KHR_push_descriptor \
    "descriptors written per draw instead of copied per pass" \
    "one more copy per draw: visible at high draw counts"
check should VK_EXT_mutable_descriptor_type \
    "a descriptor rewritten with another type in place" \
    "DXVK keeps one pool per type: more memory, more barriers"
check should VK_EXT_extended_dynamic_state \
    "state changes without a new pipeline object" \
    "more pipeline objects a frame: slower first minutes of a level"
check should VK_EXT_extended_dynamic_state2 \
    "the second half of the same" \
    "those state changes rebuild a pipeline"
check should VK_KHR_shader_float_controls \
    "D3D's float behaviour in shaders (Vulkan 1.2 core)" \
    "shaders go through a slower path"
check should VK_EXT_4444_formats \
    "A4R4G4B4 render targets, which D3D9 titles use" \
    "those targets are emulated: slower UI in older titles"
check should VK_EXT_depth_clip_enable \
    "D3D9's clip planes" \
    "clip planes are emulated in the shader"
check should VK_KHR_maintenance5 \
    "the 2024+ maintenance DXVK and VKD3D-Proton prefer" \
    "the older path through the same work"
check should VK_KHR_shader_integer_dot_product \
    "SM 6.x integer dot products" \
    "VKD3D-Proton emulates them in the shader"

# ---- d) optional: named so a missing one is not read as a cause ----------------------------------------------------
echo
echo "d) optional (no game needs these to run)"
check note VK_EXT_descriptor_buffer \
    "DXVK 2.3+'s descriptor path when a driver has it" \
    "absent, optional: DXVK uses descriptors the older way"
check note VK_EXT_mesh_shader \
    "native Vulkan games (a UE5-era title that asks for it)" \
    "absent, optional: DXVK and VKD3D-Proton do not use it"
check note VK_EXT_multi_draw \
    "several draws in one call" \
    "absent, optional: one call per draw"
check note VK_KHR_fragment_shader_barycentric \
    "VKD3D-Proton's barycentrics for SM 6.8-style shaders" \
    "absent, optional: those shaders take another path"
check note VK_EXT_swapchain_maintenance1 \
    "presents the session can merge" \
    "absent, optional: one present per frame"
check note VK_EXT_external_memory_dma_buf \
    "dma-bufs in and out: zink's loader_dri3 handoff, Chrome's GpuMemoryBuffer" \
    "absent, optional for games: that client path cannot run at all here (the vendor ICD has none, which is why its session forces kopper)"
check note VK_KHR_external_semaphore_fd \
    "fences across processes: zink's implicit synchronisation (Turnip has it from turnip-external-semaphore-fd.patch)" \
    "absent, optional for games: zink has no implicit synchronisation"
check note VK_ANDROID_external_memory_android_hardware_buffer \
    "the zero-copy AHardwareBuffer swapchain: only the vendor WSI reads it" \
    "absent, optional for games: Turnip has none and presents through dma-bufs instead"

# ---- e) the GL side ------------------------------------------------------------------------------------------------
echo
echo "e) the GL a program is given (zink over this driver)"
if command -v eglinfo >/dev/null 2>&1; then
    if [ -n "$gl" ]; then
        case "$gl" in
            4.6*) pass "$(printf '%-42s %s' "OpenGL 4.6 core" "zink's ceiling: a GL game that asks for 4.6 gets it ($renderer)")" ;;
            4.[0-5]*) note "$(printf '%-42s %s' "OpenGL ${gl%% *}" "below 4.6: a GL game that asks for it is refused ($renderer)")" ;;
            *) note "$(printf '%-42s %s' "OpenGL ${gl%% *}" "this is not a 4.x context ($renderer)")" ;;
        esac
    else
        unmet "e) eglinfo gave no core profile version: the GL side was not read"
    fi
    [ -n "$gles" ] && note "$(printf '%-42s %s' "${gles%% Mesa*}" "ANGLE's path for Chrome, Steam's webhelper and Electron apps")"
else
    unmet "e) eglinfo is missing (mesa-utils): the GL side was not read"
fi

echo
case "$driver_read" in
    Turnip*) note "the vendor session was not read: 1.0 asks for both drivers, run this in a vendor session as well (XDESK_VENDOR_VULKAN=1)" ;;
    vendor*) note "the plain (Turnip) session was not read: 1.0 asks for both drivers, run this in one as well" ;;
    *)       note "which driver this was is not named by a renderer: a run in the other session kind may be missing" ;;
esac
note "this is the driver's answer, not a game's: whether a title runs is what linux/check/steam-check.sh and a human see"

echo
if [ "$failures" -gt 0 ]; then
    echo "${red}$failures row(s) of what a game cannot run without failed.${plain}"
else
    echo "${green}Every extension DXVK, VKD3D-Proton and zink cannot run without is there.${plain}"
fi
exit "$failures"
