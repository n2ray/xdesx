#!/bin/bash
# Why a decoded frame is not zero-copy on this phone, and why mpv dies on the way: run this instead of guessing.
#
#   xdesx-gpu-run turnip bash hwvideo-debug.sh          # the stack this round tests (Zink on Turnip)
#   bash hwvideo-debug.sh                               # whatever the session has
#   HWVIDEO_SKIP=chrome,mpv bash hwvideo-debug.sh        # sections to leave out: env,probe,chrome,mpv,pacing
#
# It changes nothing and installs nothing. It answers, in order:
#
#   1. env     which GL/VA/Vulkan the session has, and the extensions a client is offered (GLX_EXT_texture_from_pixmap
#              is the one Chrome's X11 pixmap path needs; EGL_EXT_image_dma_buf_import is the one it would rather have).
#   2. probe   import-probe.py: the frame the decoder exports (fourcc, planes, modifier), this X server's DRI3 answer,
#              Mesa's EGL import (mpv's path) and ANGLE's own (Chrome's path), step by step.
#   3. chrome  Chrome once with the VLOG of the pixmap binding on (which of the three calls fails, if any), then twice
#              more to compare backends: ANGLE_DEFAULT_PLATFORM=vulkan (what users would get with no flag) and
#              --use-angle=vulkan. Frames dropped and CPU of the whole browser for each.
#   4. mpv     mpv --hwdec=vaapi, plain and under gdb if gdb is there, for the segfault's backtrace.
#   5. pacing  glxgears with vblank_mode=0 and =1: whether this X server's vblank/Present paces a client at all.
#
# Needs what phone-check.sh needs (a desktop Ubuntu with Chrome, mpv, mesa-utils-extra, x11-utils, python3).
set -u

clip=${HWVIDEO_CLIP:-$HOME/cbt/v.mp4}
page=${HWVIDEO_PAGE:-file://$HOME/cbt/t.html#video}
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-hwvideo-debug.XXXXXX")
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
skip=",${HWVIDEO_SKIP:-},"
groups=()
want() { case "$skip" in *",$1,"*) return 1 ;; *) return 0 ;; esac; }

bold=$(printf '\033[1m'); dim=$(printf '\033[2m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then bold=; dim=; plain=; fi
step() { printf '\n%s== %s%s\n' "$bold" "$*" "$plain"; }
note() { printf '   %s\n' "$*"; }
found() { printf '   %s\n' "$*"; }
oops() { printf '   !! %s\n' "$*"; }

cleanup() {
    local file group pid
    for file in "${groups[@]:-}"; do
        [ -n "$file" ] || continue
        group=$(cat "$file" 2>/dev/null) || continue
        [ -n "$group" ] && kill -KILL -- "-$group" 2>/dev/null
    done
    for pid in $(pgrep -f "xdesk-hwvideo-debug\." 2>/dev/null); do kill -KILL "$pid" 2>/dev/null; done
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

[ -r "$clip" ] || oops "no $clip: the Chrome and mpv sections need a 1080p clip (HWVIDEO_CLIP=... to name another)"
[ -n "${DISPLAY:-}" ] || oops "DISPLAY is not set: run this in the desktop's terminal (or under xdesx-gpu-run)"

# ------------------------------------------------------------------------------------------------ 1. environment
if want env; then
    step "env: what this session gives a client"
    found "$(uname -sr), $(getconf LONG_BIT)-bit"
    for name in DISPLAY XDG_SESSION_TYPE MESA_LOADER_DRIVER_OVERRIDE ZINK_DESCRIPTORS TU_DEBUG vblank_mode \
                LIBVA_DRIVER_NAME TERMUX_VA_BRIDGE TERMUX_VA_GPU_BACKEND TERMUX_VA_X11_DRI3 VK_DRIVER_FILES \
                ANGLE_DEFAULT_PLATFORM LD_PRELOAD; do
        eval "value=\${$name-}"
        [ -n "$value" ] && found "$name=$value"
    done
    if command -v eglinfo >/dev/null; then
        timeout 20 eglinfo -B -p x11 2>/dev/null | grep -iE 'renderer|vendor|version string' | head -4 |
            while read -r line; do found "eglinfo: $(echo "$line" | sed 's/^ *//')"; done
    else
        note "no eglinfo (sudo apt install mesa-utils-extra)"
    fi
    if command -v glxinfo >/dev/null; then
        # The client GLX extension list is where GLX_EXT_texture_from_pixmap shows up - and with it, whether Mesa
        # thinks the render and display GPU are the same device (src/glx/dri3_glx.c: can_EXT_texture_from_pixmap).
        extensions=$(timeout 20 glxinfo 2>/dev/null | sed -n '/^client glx extensions/,/^$/p')
        for name in GLX_EXT_texture_from_pixmap GLX_EXT_buffer_age GLX_MESA_query_renderer; do
            if echo "$extensions" | grep -qw "$name"; then
                found "client GLX: $name yes"
            else
                oops "client GLX: $name NO"
            fi
        done
        timeout 20 glxinfo -B 2>/dev/null | grep -iE 'OpenGL renderer|OpenGL version' | sed 's/^ */   /'
    else
        note "no glxinfo (sudo apt install mesa-utils)"
    fi
    if ls /usr/share/vulkan/icd.d/*.json >/dev/null 2>&1; then
        found "Vulkan ICDs: $(ls /usr/share/vulkan/icd.d/*.json | xargs -n1 basename | tr '\n' ' ')"
    fi
    if command -v vulkaninfo >/dev/null; then
        # What a Vulkan-backed Chrome or ANGLE needs: an X11 surface, dma-buf import, and DRM format modifiers.
        for name in VK_KHR_xcb_surface VK_EXT_external_memory_dma_buf VK_EXT_image_drm_format_modifier \
                    VK_KHR_external_semaphore_fd; do
            if timeout 60 vulkaninfo 2>/dev/null | grep -qw "$name"; then
                found "Vulkan: $name yes"
            else
                oops "Vulkan: $name NO"
            fi
        done
    else
        note "no vulkaninfo (sudo apt install vulkan-tools) - the Vulkan checks are skipped"
    fi
fi

# ----------------------------------------------------------------------------------------------- 2. the probe
if want probe; then
    step "probe: the frame, and every import of it, step by step"
    if [ -r "$here/import-probe.py" ]; then
        timeout 120 python3 "$here/import-probe.py" 2>&1 | tee "$work/probe.log" | sed 's/^/   /'
        case "$(tail -3 "$work/probe.log")" in
            *"STEP 1 FAILS"*|*"STEP 2 FAILS"*|*"STEP 3 FAILS"*)
                oops "Chrome's X11 pixmap import fails on this stack: the step it names is the answer" ;;
        esac
    else
        oops "no import-probe.py next to this script"
    fi
    # The driver's own ARGB frame (NV12 -> VideoProc -> dma-buf), which is what Chrome's X11 binding is handed: the
    # export, the plane, the stride and whether an X server could map it - no X needed, so this half also answers
    # over SSH.
    if [ -r "$here/va-probe.c" ] && command -v cc >/dev/null; then
        if cc -O1 -g -o "$work/va-probe" "$here/va-probe.c" -lva -lva-drm 2>"$work/va-probe-build.log"; then
            timeout 120 "$work/va-probe" >"$work/va-probe.log" 2>&1
            found "va-probe: status $? (0 all steps, 2 a named failure, 139 a crash)"
            grep -E '^>|FAIL' "$work/va-probe.log" | sed 's/^/   /' | tail -40
            cp "$work/va-probe.log" "$HOME/cbt/va-probe.log" 2>/dev/null
        else
            oops "va-probe.c did not compile: $(head -3 "$work/va-probe-build.log")"
            oops "   it needs libva-dev: sudo apt install libva-dev"
        fi
    else
        oops "no va-probe.c next to this script (or no cc): the exported ARGB frame is not tested"
    fi
fi

# -------------------------------------------------------------------------------------------------- 3. chrome
chrome=$(command -v google-chrome-stable || command -v google-chrome || command -v chromium)
ticks() {
    local total=0 pid value
    for pid in $(pgrep -f -- "$1" 2>/dev/null); do
        [ -r "/proc/$pid/stat" ] || continue
        value=$(awk '{print $14 + $15}' "/proc/$pid/stat" 2>/dev/null) || continue
        total=$((total + ${value:-0}))
    done
    echo "$total"
}
# $1 log, then the arguments; prints "<cpu percent> <frames> <dropped>"
chrome_run() {
    local log=$1 profile pidfile before after tck
    shift
    profile=$(mktemp -d "$work/profile.XXXXXX")
    pidfile=$profile/pid
    setsid sh -c 'echo $$ >"$1"; shift; exec timeout --foreground --kill-after=5 60 "$@"' sh "$pidfile" "$chrome" \
        --user-data-dir="$profile" --no-first-run --no-default-browser-check --no-sandbox \
        --disable-extensions --disable-sync --disable-background-networking --disable-component-update \
        --autoplay-policy=no-user-gesture-required --enable-logging=stderr --log-level=0 \
        --window-size=1280,720 "$@" "$page" >"$log" 2>&1 &
    launcher=$!
    groups+=("$pidfile")
    sleep 5
    before=$(ticks "$profile")
    sleep 15
    after=$(ticks "$profile")
    kill -TERM -- "-$(cat "$pidfile" 2>/dev/null)" 2>/dev/null
    wait "$launcher" 2>/dev/null
    tck=$(getconf CLK_TCK)
    echo "$(( (after - before) * 100 / (tck * 15) )) $(grep -oE 'VIDEO total [0-9]+ dropped [0-9]+' "$log" | tail -1 |
        awk '{print $3, $5}')"
}
chrome_report() {
    local label=$1 result=$2 log=$3 cpu frames dropped
    read -r cpu frames dropped <<<"$result"
    found "$label: CPU ${cpu}% of a core, video frames ${frames:-?} dropped ${dropped:-?}"
    grep -oE '"RENDERER [^"]+' "$log" | head -1 | sed 's/^"RENDERER /   renderer: /'
    grep -oE '"HWDEC [A-Za-z0-9._-]+ (true|false)' "$log" | sort -u | sed 's/^"HWDEC /   hwdec: /'
}
if want chrome && [ -n "$chrome" ]; then
    step "chrome: which of the three calls fails, and what the Vulkan backend would give"
    if [ -r "$clip" ]; then
        vlog=$work/chrome-vlog.log
        vmodules=native_pixmap_egl_x11_binding=1,native_pixmap_egl_binding=1,x11_surface_factory=1
        vmodules=$vmodules,ozone_image_backing=1,ozone_image_gl_textures_holder=1,shared_image_manager=1
        # DMD_VA_PROBE/DMD_VA_LOG: the driver's own account of what Chrome asked it for (surface attributes,
        # imported buffers, every export) in the same log as the GL-side rejection - the two halves of one frame.
        result=$(DMD_VA_PROBE=1 DMD_VA_LOG=1 chrome_run "$vlog" \
            --hardware-video-device-path=/dev/kgsl-3d0 --vmodule="$vmodules")
        chrome_report "same backend as today" "$result" "$vlog"
        for what in 'create surfaces format=0x20000' 'tva-export plane=0' 'tva-va: prime'; do
            found "driver log: $(grep -c -- "$what" "$vlog") line(s) with \"$what\""
        done
        # The one line that names the failing call, from ui/ozone/platform/x11/native_pixmap_egl_x11_binding.cc
        why=$(grep -oE '(Could not import the dma-buf as an XPixmap[^"]*|Unable to initialize binding from pixmap|Unable to bind the GL texture|Format [0-9A-Za-z_]+ is unsupported[^"]*|The native pixmap size[^"]*)' \
            "$vlog" | sort | uniq -c | sort -rn | head -4)
        if [ -n "$why" ]; then
            found "the X11 pixmap binding said:"
            echo "$why" | sed 's/^ */     /'
        else
            found "the pixmap binding logged no rejection: grep -c ProduceSkiaGanesh = $(grep -c ProduceSkiaGanesh "$vlog")"
        fi
        found "log: $vlog (kept: $HOME/cbt/chrome-vlog.log)"
        cp "$vlog" "$HOME/cbt/chrome-vlog.log" 2>/dev/null

        vulkan=$work/chrome-vulkan-env.log
        result=$(ANGLE_DEFAULT_PLATFORM=vulkan chrome_run "$vulkan" --hardware-video-device-path=/dev/kgsl-3d0)
        chrome_report "ANGLE_DEFAULT_PLATFORM=vulkan (no flag: this is what users would get)" "$result" "$vulkan"
        grep -oE '(GLDisplayEGL|angle)[^"]*(initializ|fail)[^"]*' "$vulkan" | head -2 | sed 's/^/   /'

        flag=$work/chrome-vulkan-flag.log
        result=$(chrome_run "$flag" --hardware-video-device-path=/dev/kgsl-3d0 --use-angle=vulkan)
        chrome_report "--use-angle=vulkan" "$result" "$flag"
    else
        note "no clip: skipped"
    fi
elif want chrome; then
    note "no Chrome: sudo apt install google-chrome-stable"
fi

# ----------------------------------------------------------------------------------------------------- 4. mpv
if want mpv; then
    step "mpv: the segfault's backtrace"
    if ! command -v mpv >/dev/null; then
        note "no mpv: sudo apt install mpv"
    elif [ ! -r "$clip" ]; then
        note "no clip: skipped"
    else
        mpv_args=(--hwdec=vaapi --vo=gpu --gpu-api=opengl --gpu-context=x11egl --length=8
                  --msg-level=all=debug --log-file="$work/mpv.log")
        timeout 60 mpv "${mpv_args[@]}" "$clip" >"$work/mpv.out" 2>&1
        status=$?
        found "plain run: status $status$([ "$status" -eq 139 ] && echo ' (segfault)')"
        grep -iE 'Using hardware decoding|interop|vaapi|egl|dma.buf' "$work/mpv.log" 2>/dev/null | tail -8 |
            sed 's/^/   /'
        # vaapi-copy decodes in hardware and copies the frame through the CPU: if that survives, the decoder and the
        # VO are fine and the crash is the import itself - which is what the probe's egl stage isolates.
        copy_args=("${mpv_args[@]/--hwdec=vaapi/--hwdec=vaapi-copy}")
        copy_args=("${copy_args[@]/--log-file=*/--log-file=$work/mpv-copy.log}")
        timeout 60 mpv "${copy_args[@]}" "$clip" >"$work/mpv-copy.out" 2>&1
        copy_status=$?
        found "vaapi-copy (hardware decode, CPU copy, no import): status $copy_status"
        grep -iE 'Using hardware decoding' "$work/mpv-copy.log" 2>/dev/null | tail -2 | sed 's/^/   /'
        if command -v gdb >/dev/null; then
            found "under gdb (backtrace):"
            timeout 120 gdb -batch -nx -ex 'set pagination off' -ex run -ex 'bt 25' \
                --args mpv "${mpv_args[@]}" "$clip" >"$work/mpv.gdb" 2>&1
            grep -E '^#([0-9]|1[0-9]|2[0-4]) ' "$work/mpv.gdb" | head -25 | sed 's/^/   /'
            grep -E 'Program received signal' "$work/mpv.gdb" | head -2 | sed 's/^/   /'
            if ! grep -q 'Program received signal' "$work/mpv.gdb"; then
                oops "gdb got no signal (Burrow refuses guest ptrace): the preload below does not need it"
            fi
            found "gdb output: $work/mpv.gdb (kept: $HOME/cbt/mpv.gdb)"
            cp "$work/mpv.gdb" "$HOME/cbt/mpv.gdb" 2>/dev/null
        else
            oops "no gdb: sudo apt install gdb, then run this section again (-ex run -ex bt is all it needs)"
        fi
        # The one that works under Burrow: a signal handler inside mpv, no ptrace. Each frame carries the module
        # dladdr() found it in and the offset into it, which addr2line/objdump turn back into a line.
        if [ -r "$here/segv-backtrace.c" ] && command -v cc >/dev/null; then
            cc -shared -fPIC -O1 -g -o "$work/segv-backtrace.so" "$here/segv-backtrace.c" -ldl 2>"$work/segv-build.log" \
                || oops "segv-backtrace.c did not compile: $(head -2 "$work/segv-build.log")"
            if [ -r "$work/segv-backtrace.so" ]; then
                LD_PRELOAD="$work/segv-backtrace.so" timeout 60 mpv "${mpv_args[@]}" "$clip" \
                    >"$work/mpv.segv" 2>&1
                segv_status=$?
                found "with segv-backtrace preloaded: status $segv_status$([ "$segv_status" -eq 139 ] && echo ' (segfault)')"
                sed -n '/== segv-backtrace: signal/,$p' "$work/mpv.segv" | head -40 | sed 's/^/   /'
                if ! grep -q '== segv-backtrace: signal' "$work/mpv.segv"; then
                    found "no signal: it did not crash this time ($work/mpv.segv)"
                fi
                cp "$work/mpv.segv" "$HOME/cbt/mpv.segv" 2>/dev/null
                found "segv output: $work/mpv.segv (kept: ~/cbt/mpv.segv)"
            fi
        else
            oops "no segv-backtrace.c next to this script (or no cc): the stack needs one of the two"
        fi
    fi
fi

# -------------------------------------------------------------------------------------------------- 5. pacing
if want pacing; then
    step "pacing: does this server hold a client that asks for vblank?"
    if ! command -v glxgears >/dev/null; then
        note "no glxgears: sudo apt install mesa-utils"
    else
        for mode in 0 1; do
            log=$work/gears-$mode.log
            vblank_mode=$mode timeout --foreground 12 glxgears >"$log" 2>&1 &
            gears=$!
            sleep 7
            kill "$gears" 2>/dev/null
            wait "$gears" 2>/dev/null
            frames=$(grep -oE '[0-9]+ frames in' "$log" | tail -1)
            rate=$(grep -oE '[0-9.]+ FPS' "$log" | tail -1)
            found "vblank_mode=$mode: ${frames:-no reading}, ${rate:-no rate}"
        done
        note "the session exports vblank_mode=0 (xdesk-session:137), so only a client that asks (vblank_mode=1) is"
        note "paced - by the app's own frame clock through this server's Present. Above ~60 FPS with vblank_mode=1 the"
        note "server is not pacing; at ~60 the server is fine and the unthrottled case is the session's own choice."
    fi
fi

printf '\n%s== what to send back%s\n' "$bold" "$plain"
for file in "$work"/*.log; do
    [ -r "$file" ] && printf '   %s\n' "$file"
done
printf '   %s\n' "$HOME/cbt/chrome-vlog.log $HOME/cbt/mpv.gdb (copies)"
printf '   plus this whole output\n'
