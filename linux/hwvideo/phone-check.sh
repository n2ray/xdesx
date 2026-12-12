#!/bin/bash
# What a phone has to answer for hardware video decoding: run it in the Ubuntu desktop's own terminal (not over SSH:
# the session's environment and the X display are what it tests). It installs nothing and changes nothing; it opens
# windows, plays eight seconds of video and closes them again. It works in both kinds of session - a plain one (GL on
# Zink over Turnip) and a vendor one (GL on Zink over Qualcomm's ICD) - and says which one it was in.
#
#   a) EGL on X11 has a GPU renderer, not llvmpipe: the DRI3 device an X client gets is a real GPU.
#   b) DRI3 is there and DRI3Open hands a client a file descriptor - the call this X server answered BadMatch.
#   c) mpv decodes on the phone's decoder: VA-API, no fallback, drawn through EGL - and stays alive. A segfault after
#      "Using hardware decoding" is a failure, not a pass: the frame's import is where it dies.
#   d) Chrome reports support for four codec configurations, plays the H.264 clip, keeps its GPU process, and -
#      in a vendor session - takes its frames from the bridge's AHardwareBuffers. A frame that decodes but cannot
#      become a GL texture is named as such: those frames go through the CPU, which is where a whole core of CPU and
#      the dropped frames come from (linux/hwvideo/hwvideo-debug.sh names the call).
#
#      d) also asks whether ANGLE's Qualcomm fragment-output path is off, which is the session's
#      ANGLE_FEATURE_OVERRIDES_DISABLED=explicitFragmentLocations (xdesk-session; zink-drirc-chromium.patch is gone):
#      ANGLE reads GL_VENDOR, finds no vendor it knows, falls back to the PCI vendor id 0x5143 (XDesk's identity for
#      Chrome's VA-API scan), turns on explicitFragmentLocations and writes Skia's dual-source shader as two outputs at
#      location 0 - a link error that kills the GPU process (exit_code=8704, "overlapping component ...
#      _usk_FragColor and _ufsSecondaryColorOut"). The check reads that line out of Chrome's own log, and asks Mesa
#      whether any drirc entry still spoofs the vendor for chrome's name. ANGLE_FEATURE_OVERRIDES_DISABLED= is the
#      A/B: the feature is back on and d) fails on the link error.
#
# There is no case with --hardware-video-device-path. It was the way to a decoder before the container presented
# /dev/dri/renderD128 (see the README); now plain Chrome finds the node itself, and naming a node takes Chrome past
# its own device selection - the runs that did it ended with the GPU process dead on ANGLE's Qualcomm
# explicitFragmentLocations path (exit_code=8704, "overlapping component ... _usk_FragColor and
# _ufsSecondaryColorOut"). A check must not ask for that.
#
# Needs: ~/cbt/v.mp4 (1080p H.264) and ~/cbt/t.html, which logs "HWDEC <codec> <true|false>" and
# "VIDEO total <N> dropped <M>" when it is opened as file://$HOME/cbt/t.html#video.  Case e) also needs gcc (the probe
# is compiled here) and the session's DISPLAY.
set -u

here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
clip=$HOME/cbt/v.mp4
page=file://$HOME/cbt/t.html#video
display=${DISPLAY:-}
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-phone-check.XXXXXX")
profiles=()
pids=()
groups=()
failures=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi

pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
warn() { echo "${yellow}NOTE${plain} $*"; }
# What only a human can judge: the gate's table lists it as "not verified", never as a pass.
manual() { echo "MANUAL $*"; }
# A question this check could not ask (a missing tool, a missing file): a NOTE by hand, a FAIL in the gate, because a
# check that skipped its own assertion has proved nothing.
unmet() { if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else warn "$*"; fi; }
need() { command -v "$1" >/dev/null 2>&1 && return 0; unmet "$2"; return 1; }
evidence() { sed -e 's/^/     /' "$@"; }

# The session's own answer, before anything is run: xdesx-gpu-env exports this for a vendor-enabled session only.
vendor_session=0
[ "${XDESK_VENDOR_VULKAN:-0}" = 1 ] && vendor_session=1

# The Vulkan driver behind a GL renderer string. Zink prints the Vulkan device's name and its driverID's short name;
# llvmpipe has no Vulkan driver at all, and "none" is Chrome's GPU process not answering.
driver_name() {
    case "$1" in
        "")                     echo "no GL renderer" ;;
        *QUALCOMM_PROPRIETARY*) echo "vendor (Qualcomm proprietary, driverID 8)" ;;
        *MESA_TURNIP*)          echo "Turnip (Mesa's freedreno, driverID 18)" ;;
        *llvmpipe*|*softpipe*|*swrast*) echo "llvmpipe (software)" ;;
        *)                      echo "not named by the renderer" ;;
    esac
}

cleanup() {
    local pid file group
    # Chrome runs in a session of its own (chrome_run): its GPU process and the helpers that carry no profile on their
    # command line go with the group, which killing the launcher alone does not do.
    for file in "${groups[@]:-}"; do
        [ -n "$file" ] || continue
        group=$(cat "$file" 2>/dev/null) || continue
        [ -n "$group" ] && kill -TERM -- "-$group" 2>/dev/null
    done
    for pid in "${pids[@]:-}"; do
        [ -n "$pid" ] && kill "$pid" 2>/dev/null
    done
    sleep 1
    for file in "${groups[@]:-}"; do
        [ -n "$file" ] || continue
        group=$(cat "$file" 2>/dev/null) || continue
        [ -n "$group" ] && kill -KILL -- "-$group" 2>/dev/null
    done
    # Anything of ours that outlived both: the temporary directories name them (mpv, a browser that ignored the signal)
    for pid in $(pgrep -f 'xdesk-phone-check\.' 2>/dev/null); do
        kill -KILL "$pid" 2>/dev/null
    done
    if [ ${#profiles[@]} -gt 0 ]; then rm -rf "${profiles[@]}"; fi
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

[ -r "$clip" ] || { fail "no $clip (1080p H.264, the file the checks play)"; echo "Stopped: nothing to test."; exit 1; }
[ -r "$HOME/cbt/t.html" ] || unmet "no $HOME/cbt/t.html (the page c) and d) load: all.sh installs it from linux/hwvideo/t.html)"

[ -n "$display" ] || unmet "DISPLAY is not set: run this in the desktop's terminal, not from SSH"

echo "XDesk phone check - DISPLAY=${display:-(unset)}, session=$( [ "$vendor_session" -eq 1 ] && echo "vendor (XDESK_VENDOR_VULKAN=1)" || echo "plain" )"

# a) The GPU behind an X client's rendering.
echo
echo "a) EGL renderer on X11"
egl_log=$work/egl.log
ran=""
renderer=""
# The EGL paths a program without XDesk's env takes are the ones that matter here: eglinfo asks EGL for its device,
# es2_info the same for GLES, glxinfo only GLX (install mesa-utils-extra for the first two).
for program in "eglinfo -B -p x11" "es2_info" "glxinfo -B"; do
    command -v "${program%% *}" >/dev/null || continue
    # shellcheck disable=SC2086 # the program and its options above are meant to be split
    timeout 30 $program >"$egl_log" 2>&1
    renderer=$(grep -iE 'renderer' "$egl_log" | head -3)
    [ -n "$renderer" ] || continue
    ran=$program
    break
done
if [ -z "$ran" ]; then
    fail "a) nothing answered: sudo apt install mesa-utils-extra (eglinfo, es2_info) or mesa-utils (glxinfo)"
else
    echo "   $ran:"
    echo "$renderer" | evidence
    if echo "$renderer" | grep -qiE 'llvmpipe|softpipe|swrast|software rasterizer'; then
        fail "a) the renderer is the CPU's: $(echo "$renderer" | head -1)"
    elif echo "$ran" | grep -q glxinfo; then
        unmet "a) only GLX answered ($(echo "$renderer" | head -1)): EGL was not asked (sudo apt install mesa-utils for eglinfo, es2_info)"
    else
        pass "a) GPU renderer: $(echo "$renderer" | head -1)"
        echo "   Vulkan driver: $(driver_name "$(echo "$renderer" | head -1)")"
    fi
fi

# b) DRI3, and a DRI3Open that answers with a descriptor. The test is ctypes on libxcb and libxcb-dri3, both of which
# Ubuntu has (no xcffib, no python-xlib, nothing to install); it reports the node the descriptor is for, which is
# /dev/dri/renderD128 when the container presents the phone's GPU and /dev/kgsl-3d0 when it does not.
echo
echo "b) DRI3 and DRI3Open"
if ! command -v xdpyinfo >/dev/null; then
    fail "b) xdpyinfo is missing: sudo apt install x11-utils"
else
    extensions=$work/extensions.log
    timeout 20 xdpyinfo -queryExtensions >"$extensions" 2>&1
    echo "   xdpyinfo -queryExtensions, the DRI ones:"
    grep -E '^[[:space:]]*DRI' "$extensions" | head -5 | evidence
    if grep -qw DRI3 "$extensions"; then
        pass "b) xdpyinfo lists DRI3"
    else
        fail "b) xdpyinfo does not list DRI3 (was the server started with --disable-dri3?)"
    fi
fi
open_log=$work/dri3open.log
cat >"$work/dri3open.py" <<'PY'
import ctypes, os, sys
from ctypes import POINTER, byref, c_char_p, c_int, c_ubyte, c_uint, c_ulong, c_void_p

def load(name):
    try:
        return ctypes.CDLL(name)
    except OSError as error:
        sys.exit("cannot load %s: %s" % (name, error))

x11 = load("libX11.so.6")
xcb = load("libxcb.so.1")
dri3 = load("libxcb-dri3.so.0")

x11.XOpenDisplay.argtypes = [c_char_p]
x11.XOpenDisplay.restype = c_void_p
x11.XDefaultRootWindow.argtypes = [c_void_p]
x11.XDefaultRootWindow.restype = c_ulong
xcb.xcb_connect.argtypes = [c_char_p, POINTER(c_int)]
xcb.xcb_connect.restype = c_void_p
xcb.xcb_connection_has_error.argtypes = [c_void_p]
xcb.xcb_connection_has_error.restype = c_int
dri3.xcb_dri3_open.argtypes = [c_void_p, c_uint, c_uint]
dri3.xcb_dri3_open.restype = c_uint
dri3.xcb_dri3_open_reply.argtypes = [c_void_p, c_uint, POINTER(c_void_p)]
dri3.xcb_dri3_open_reply.restype = c_void_p
dri3.xcb_dri3_open_reply_fds.argtypes = [c_void_p, c_void_p]
dri3.xcb_dri3_open_reply_fds.restype = POINTER(c_int)

display = x11.XOpenDisplay(None)
if not display:
    sys.exit("cannot open $DISPLAY")
root = x11.XDefaultRootWindow(c_void_p(display))
screen = c_int()
connection = xcb.xcb_connect(None, byref(screen))
if not connection or xcb.xcb_connection_has_error(c_void_p(connection)):
    sys.exit("cannot connect to the X server with libxcb")

cookie = dri3.xcb_dri3_open(c_void_p(connection), c_uint(root), 0)
error = c_void_p()
reply = dri3.xcb_dri3_open_reply(c_void_p(connection), cookie, byref(error))
if not reply:
    # xcb_generic_error_t: response_type, error_code, sequence, ...
    code = ctypes.cast(error, POINTER(c_ubyte))[1] if error else None
    sys.exit("DRI3Open failed (X error %s)" % code)
fds = dri3.xcb_dri3_open_reply_fds(c_void_p(connection), c_void_p(reply))
if fds[0] < 0:
    sys.exit("DRI3Open answered without a file descriptor")
try:
    where = os.readlink("/proc/self/fd/%d" % fds[0])
except OSError:
    where = "?"
print("DRI3Open -> fd %d -> %s" % (fds[0], where))
PY
if ! command -v python3 >/dev/null; then
    unmet "python3 is missing (xdesk-core installs it): DRI3Open not tested"
elif timeout 20 python3 "$work/dri3open.py" >"$open_log" 2>&1; then
    pass "b) $(head -1 "$open_log")"
else
    fail "b) DRI3Open: $(head -1 "$open_log")"
fi

# c) mpv, on the decoder and on the GPU: VA-API for the stream, EGL for the window.
echo
echo "c) mpv --hwdec=vaapi, EGL on X11, 8 s"
mpv_log=$work/mpv.log
if ! command -v mpv >/dev/null; then
    unmet "mpv is missing (sudo apt install mpv): the decoder was not exercised"
else
    timeout 60 mpv --hwdec=vaapi --vo=gpu --gpu-api=opengl --gpu-context=x11egl --length=8 \
        --msg-level=vd=info,vo=info,vo/gpu=info "$clip" >"$mpv_log" 2>&1
    status=$?
    grep -iE 'using hardware decoding|using software decoding|fallback|VO: \[|error|failed' "$mpv_log" | evidence || true
    # A crash after "Using hardware decoding" is still a crash: it used to be reported as a pass because the decoder
    # line came first, and the frame's import (the whole point of the check) is where it dies.
    if [ "$status" -eq 139 ] || [ "$status" -eq 134 ]; then
        fail "c) mpv started on the decoder and then crashed (status $status) on the frame's import"
        evidence "$mpv_log" | tail -5
        warn "   the stack: LD_PRELOAD of linux/hwvideo/segv-backtrace.c, or hwvideo-debug.sh's mpv section"
    elif grep -qi 'using hardware decoding (vaapi)' "$mpv_log"; then
        if grep -qiE 'using software decoding|falling back to software decoding' "$mpv_log"; then
            if [ "$vendor_session" -eq 1 ]; then
                # mpv's zero-copy is EGL_EXT_image_dma_buf_import per plane, and the vendor ICD has no dma-buf import at
                # all - which is why the bridge hands it two AHardwareBuffers, one per plane (README, "Design A,
                # phase 2"). The Mesa that does it is the system's (xdesk-gpu installed it); a fallback means its zink
                # refused the AHB import, and the log line below says so.
                fail "c) mpv fell back to software decoding: $(grep -iE 'software decoding|falling back to software decoding' "$mpv_log" | head -1)"
                warn "   a vendor session can only import an AHardwareBuffer; the NV12 planes are two of them (phase 2)."
                warn "   Tell them apart with: DMD_VA_LOG=1 mpv --hwdec=vaapi ... 2>&1 | grep 'AHardwareBuffer NV12'"
                warn "   (two 'registered' lines per surface = the AHB path; a zink line about 'not an AHardwareBuffer' is"
                warn "   the import itself)"
            else
                fail "c) hardware decoding started and then fell back: $(grep -iE 'software decoding|falling back to software decoding' "$mpv_log" | head -1)"
            fi
        elif [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
            fail "c) mpv did not stop after --length=8 (timeout, status $status)"
        elif [ "$status" -ne 0 ]; then
            fail "c) mpv exited $status after decoding in hardware: $(tail -2 "$mpv_log" | head -1)"
        else
            pass "c) $(grep -i 'using hardware decoding' "$mpv_log" | head -1)"
        fi
    else
        fail "c) mpv did not decode on the phone's decoder (status $status)"
        evidence "$mpv_log" | tail -20
    fi
fi

# d) Chrome, plain: no --hardware-video-device-path, no per-application setting. Chrome links its own libdrm and
# enumerates /dev/dri itself, so this is the check that the node the container presents is found and used - by the
# browser a user starts. Its own GPU scan has to name the same device: Chrome compares the two, and that comparison is
# why libpci3 is a dependency (ANGLE's PCI scan reads the same sysfs tree libdrm does; without it the scan is Vulkan's,
# whose 32-bit device id no PCI device can carry).
chrome=
if [ -x /opt/google/chrome/google-chrome ]; then
    chrome=$(command -v google-chrome-stable || command -v google-chrome || true)
fi
[ -n "$chrome" ] || chrome=$(command -v chromium || true)
ticks() {   # CPU ticks of every process of one Chrome profile
    local total=0 pid value
    for pid in $(pgrep -f -- "$1" 2>/dev/null); do
        [ -r "/proc/$pid/stat" ] || continue
        value=$(awk '{print $14 + $15}' "/proc/$pid/stat" 2>/dev/null) || continue
        total=$((total + ${value:-0}))
    done
    echo "$total"
}
chrome_run() {  # $1 log, extra arguments after it; prints the CPU percentage of the 15 s window, the browser's status
                # and whether the browser was still there when the window ended
    local log=$1 profile pidfile launcher before after held tck status up
    shift
    profile=$(mktemp -d "$work/profile.XXXXXX")
    profiles+=("$profile")
    pidfile=$profile/pid
    # A session of its own, so that everything Chrome starts shares one process group: its GPU process and its helpers
    # do not carry --user-data-dir, but they do inherit the group, and that is what cleanup signals. timeout runs the
    # browser in that same group (--foreground: it does not make one of its own), and is only there for a browser that
    # hung before the window below ended.
    # 20 s of page: 5 s for the browser to start and load, then a 15 s window in which CPU time and frames are counted.
    # XDESK_AHB_DEBUG=1 only adds lines to the log (the fd -> AHardwareBuffer table, and zink's lookups in it), which
    # is how the run below says which route the frames took; it changes no behaviour.
    setsid sh -c 'echo $$ >"$1"; shift; exec timeout --foreground --kill-after=5 60 "$@"' sh "$pidfile" env XDESK_AHB_DEBUG=1 \
        "$chrome" --user-data-dir="$profile" --no-first-run --no-default-browser-check --no-sandbox \
        --disable-extensions --disable-sync --disable-background-networking --disable-component-update \
        --autoplay-policy=no-user-gesture-required --enable-logging=stderr --log-level=0 \
        --window-size=1280,720 "$@" "$page" >"$log" 2>&1 &
    launcher=$!
    groups+=("$pidfile")
    sleep 5
    before=$(ticks "$profile")
    sleep 15
    after=$(ticks "$profile")
    # Whether the browser was still there when the window ended, asked before the signal: its status does not say it.
    # A browser the run stops answers with 0 as readily as with 143 (chrome_left, below), so this is the fact the status
    # is then read against.
    up=0
    pgrep -f -- "$profile" >/dev/null 2>&1 && up=1
    kill -TERM -- "-$(cat "$pidfile" 2>/dev/null)" 2>/dev/null
    wait "$launcher" 2>/dev/null
    status=$?
    tck=$(getconf CLK_TCK)
    held=$(( (after - before) * 100 / (tck * 15) ))
    echo "$held $status $up"
}
# Whether Chrome's exit is its own or this run's: $1 its status, $2 whether the browser was still there when the 15 s
# window ended. A browser that was gone had already handed back a status of its own, whatever it was. A browser that
# was still playing was ended by this run (SIGTERM, then the kill, then timeout's own 124), and Chrome answers SIGTERM
# by ending itself either way: chrome::SessionEnding() writes what it can, then calls
# TerminateCurrentProcessImmediately(0); only when it cannot hand that to its UI thread (no task runner) does it
# re-raise the signal and die of it (143; a browser that will not quit at all is KILLed, 137). So a status of 0 from a
# browser that was running is this run's doing, not a browser that left - and any other status from one is not a stop,
# and stays the failure it is.
chrome_left() {
    [ "$2" -eq 0 ] && return 0
    case $1 in 0|124|137|143) return 1 ;; esac
    return 0
}
hwdec_lines() { grep -oE 'HWDEC [A-Za-z0-9._-]+ (true|false)' "$1" | sort -u; }
video_line() { grep -oE 'VIDEO total [0-9]+ dropped [0-9]+' "$1" | tail -1; }
if [ -z "$chrome" ]; then
    unmet "no Chrome or Chromium (sudo apt install google-chrome-stable): the browser was not asked"
else
    echo
    echo "d) $chrome, plain, 20 s"
    log=$work/chrome.log
    run=$(chrome_run "$log")
    read -r held status up <<<"$run"
    decodes=$(hwdec_lines "$log")
    video=$(video_line "$log")
    consoles=$(grep -ac 'INFO:CONSOLE' "$log" 2>/dev/null || true)
    echo "   CPU: $held % of one core, $consoles page message(s)"
    # What the browser did on its own: nothing, when it was still playing at the end of the window and the run's own
    # SIGTERM ended it (0, 143 - or 137/124 from the kill and timeout above, chrome_left). A status of its own is the
    # one a browser that was already gone handed back, and that is the browser's exit, not the page's.
    died=0
    if chrome_left "$status" "$up"; then
        died=1
        if [ "$up" -eq 0 ] && [ "$status" -gt 128 ]; then
            fail "d) Chrome died on its own: signal $((status - 128)) on $(uname -m), after $consoles page message(s)"
        elif [ "$up" -eq 0 ]; then
            fail "d) Chrome exited on its own with status $status, after $consoles page message(s)"
        else
            fail "d) Chrome exited $status when the run stopped it, after $consoles page message(s): not a clean stop"
        fi
        if grep -qiE 'Check failed|FATAL:' "$log"; then
            grep -iE 'Check failed|FATAL:' "$log" | head -2 | evidence
        else
            warn "   no CHECK line in its log: the last lines below are all it said (a browser that dies before the page:"
            warn "   the container's shared-memory setup, the GPU stack, or the browser itself, not this check)"
        fi
        tail -3 "$log" | evidence
        if [ -n "$video" ]; then
            warn "   the page had run to $video when the browser went: the death is what this item reports, not the page"
        else
            warn "   the page never got a browser: its lines cannot be here, so only the death is reported."
        fi
    fi
    renderer=$(grep -oE '"RENDERER [^"]+' "$log" | head -1)
    renderer=${renderer#\"RENDERER }
    if [ -n "$renderer" ]; then
        echo "   GL renderer: $renderer"
        echo "   Vulkan driver: $(driver_name "$renderer")"
        case "$renderer" in
            *QUALCOMM_PROPRIETARY*)
                [ "$vendor_session" -eq 1 ] || warn "d) the session is not vendor-enabled but Chrome rendered on the vendor driver"
                ;;
            *MESA_TURNIP*)
                [ "$vendor_session" -eq 0 ] || warn "d) the session is vendor-enabled but Chrome rendered on Turnip: the AHB path did not run"
                ;;
        esac
    else
        echo "   GL renderer: none (the GPU process did not answer)"
    fi
    # ANGLE's explicitFragmentLocations writes layout(location = 0) on every fragment output that has no location of
    # its own, so Skia's dual-source blend shader reaches Mesa as two outputs at location 0 index 0 and fails to link
    # ("overlapping component is assigned to fragment shader outputs"). ANGLE turns that workaround on when it
    # classifies the GPU as Qualcomm's own driver - here it does, from the PCI identity XDesk presents - so the session
    # turns the one feature off for every Chromium process (xdesk-session, ANGLE_FEATURE_OVERRIDES_DISABLED). This log
    # is the evidence, whether or not this run happened to draw a blend: Mesa's linker line appears in it the moment
    # such a program is linked.
    overlaps=$(grep -c 'overlapping component is assigned to fragment shader outputs' "$log" 2>/dev/null)
    if [ "${overlaps:-0}" -gt 0 ]; then
        fail "d) ANGLE's Qualcomm fragment-output path is on: $overlaps link error(s), each of which kills the GPU process. The session must export ANGLE_FEATURE_OVERRIDES_DISABLED=explicitFragmentLocations (xdesk-session; this run has \"${ANGLE_FEATURE_OVERRIDES_DISABLED:-nothing}\")"
        grep -m1 'overlapping component' "$log" | sed -e 's/^/     /'
    else
        echo "   ANGLE's Qualcomm fragment-output path: off (no 'overlapping component' link error in this run)"
    fi
    # And the vendor is the phone's own again: no drirc entry answers ANGLE's vendor question for chrome's name
    # (zink-drirc-chromium.patch is deleted, xdesk17). Asked in Chrome's name so the answer does not depend on what
    # this run drew; there is one GL driver in either kind of session, the system Mesa's libgallium.
    if [ -n "$display" ] && command -v glxinfo >/dev/null; then
        vendor=$(MESA_DRICONF_EXECUTABLE_OVERRIDE=chrome glxinfo -B 2>/dev/null | sed -n 's/^OpenGL vendor string: //p' | head -1)
        case "$vendor" in
            *angleisbroken*)
                fail "d) a drirc entry still spoofs the GL vendor for Chrome's name (\"$vendor\"): the phone is meant to report the vendor it has (zink-drirc-chromium.patch was deleted in xdesk17)" ;;
            "")
                unmet "d) could not ask Mesa what vendor it reports on $display: is glxinfo working?" ;;
            *)
                echo "   GL vendor under Chrome's name: $vendor - Mesa's own answer, no Chromium-only entry" ;;
        esac
    else
        unmet "d) glxinfo or a display is missing (sudo apt install mesa-utils; run it in the desktop's terminal): the GL vendor was not asked"
    fi
    [ -n "$decodes" ] && echo "$decodes" | evidence
    [ -n "$video" ] && echo "   $video"
    problems=0
    # The frame the decoder produced is a dma-buf, and Chrome has to turn it into a GL texture once per frame to draw
    # it. When it cannot, it composites that frame through the CPU instead: that is where the dropped frames and the
    # whole core of CPU come from, and the lines below are the reason. hwvideo-debug.sh names the call that refuses.
    representations=$(grep -c 'OzoneImageBacking::ProduceSkiaGanesh failed to create GL representation' "$log" 2>/dev/null)
    # What the driver was asked for, and therefore which of Chrome's two paths ran: with GL on X11 it takes the
    # AR24 (BGRA) route - a VA_RT_FORMAT_RGB32 surface per frame, filled by the driver's VPP - because its X11
    # binding takes BGRA/BGRX pixmaps only. NV12 straight through needs EGL_EXT_image_dma_buf_import, which ANGLE's
    # GLX backend does not have (native_pixmap_egl_x11_binding.cc, GetNativePixmapSupportType).
    argb=$(grep -c 'create surfaces format=0x20000' "$log" 2>/dev/null)
    vpp=$(grep -c 'begin picture context=.* target=' "$log" 2>/dev/null)
    [ "${argb:-0}" -gt 0 ] && echo "   the decoder was asked for ARGB: $argb VA_RT_FORMAT_RGB32 surface(s), $vpp picture(s)"
    # Which route the frame took to become a texture. In a vendor session the bridge allocates each surface as an
    # AHardwareBuffer and registers its dma-buf in libgallium's fd table, which is what zink imports; a plain session
    # keeps the dma-heap buffer and zink imports that. Registered once per surface, not per frame.
    surfaces=$(grep -oE 'xdesk-ahb: register .* ino=[0-9]+' "$log" 2>/dev/null | grep -oE 'ino=[0-9]+' | sort -u | wc -l)
    if [ "$vendor_session" -eq 1 ]; then
        if [ "${XDESK_VA_AHB:-1}" = 0 ]; then
            warn "d) XDESK_VA_AHB=0: the frames are dma-heap buffers on a driver that cannot import one - this run prices"
            warn "   that failure, it does not say whether the AHardwareBuffer route works"
        elif [ "$surfaces" -gt 0 ]; then
            echo "   frames: $surfaces AHardwareBuffer surface(s) registered by the bridge"
            if ! grep -q 'xdesk-ahb: lookup .*: hit' "$log"; then
                fail "d) no successful AHardwareBuffer lookup in the vendor session"; problems=1
            fi
        else
            fail "d) no AHardwareBuffer surface was registered in the vendor session"; problems=1
        fi
    else
        echo "   frames: dma-heap buffers (a plain session's route; the fd -> AHardwareBuffer table is a vendor session's)"
    fi
    if [ "${representations:-0}" -gt 0 ]; then
        fail "d) every frame failed to become a GL texture ($representations times): the video runs through the CPU"
        grep -m1 'incompatible backing' "$log" | sed -e 's/^/     /'
        warn "   which call refuses, and what the frame is: linux/hwvideo/hwvideo-debug.sh"
        problems=1
    fi
    # A page that never got a browser has no lines to report (died=1 above): what the page would have said is not a
    # second failure, it is the same one.
    if [ "$died" -eq 0 ]; then
        if [ -z "$decodes" ]; then
            if [ "${consoles:-0}" -eq 0 ]; then
                fail "d) no HWDEC line: Chrome never ran the page at $page (not one page message in its log)"; problems=1
            else
                fail "d) no HWDEC line: the page ran and logged no decoder verdict (is it at $page?)"; problems=1
            fi
        else
            # t.html queries WebCodecs support for four configurations but only plays v.mp4.
            for codec in avc1.640028 vp09.00.40.08 av01.0.08M.08 hev1.1.6.L120.90; do
                if ! grep -Fxq "HWDEC $codec true" <<<"$decodes" || grep -Fxq "HWDEC $codec false" <<<"$decodes"; then
                    fail "d) Chrome did not confirm support for $codec with prefer-hardware"; problems=1
                fi
            done
        fi
        if [ -n "$video" ]; then
            total=$(echo "$video" | awk '{print $3}'); dropped=$(echo "$video" | awk '{print $5}')
            # At most 1 % dropped, measured over the whole sample including startup.
            if [ "$total" -eq 0 ]; then
                fail "d) $video"; problems=1
            elif [ $((dropped * 100)) -gt "$total" ]; then
                fail "d) more than 1 % of the frames dropped: $video"; problems=1
            fi
        else
            fail "d) no VIDEO line from the page"; problems=1
        fi
    fi
    for line in 'GPU process exited' 'SharedImageBackingFactory' 'GPU process is not responding'; do
        if grep -qi -- "$line" "$log"; then
            fail "d) the GPU stack broke: $(grep -i -- "$line" "$log" | head -1)"; problems=1
        fi
    done
    [ "$died" -eq 0 ] && [ "$problems" -eq 0 ] && pass "d) H.264 playback, four prefer-hardware configurations supported, $(driver_name "${renderer:-}")"
    echo "   log: $log"
    cp "$log" "$HOME/cbt/chrome.log" 2>/dev/null && echo "   kept: ~/cbt/chrome.log"
fi

# e) Firefox's import of a decoded frame, in the two shapes it has: this process, and a second one. Firefox decodes in
# its RDD process and composites in another, so the frame reaches its compositor as a dma-buf fd in a process that never
# made the buffer; mpv and Chrome import where they decoded. On the vendor ICD zink imports AHardwareBuffers, and the
# table that maps an fd to one lives in the process that allocated it - so the second shape had no import at all, and a
# YUV shader with nothing bound reads zeros: the solid green picture. zink-ahb-session-socket asks the process that
# made the buffer for it over the session's socket (the platform's AHardwareBuffer handle), so such an fd is imported as
# the AHardwareBuffer it is (round 102).
#
# The probe renders a known pattern through EGL_LINUX_DMA_BUF_EXT - the call Firefox's compositor makes - and reads it
# back, so the answer is the pixels and not a return code: the pattern, all zeros, or the pattern at another pitch.
echo
echo "e) Firefox's import shape: EGL_LINUX_DMA_BUF_EXT in this process and in a second one, pixels read back"
probe_src=$here/ff-import-probe.c
[ -r "$probe_src" ] || probe_src=$HOME/cbt/ff-import-probe.c
probe=$work/ff-import-probe
if [ ! -r "$probe_src" ]; then
    unmet "e) ff-import-probe.c is not next to this script (linux/hwvideo/ff-import-probe.c): the import was not measured"
elif ! need gcc "e) gcc is missing: the probe could not be built"; then
    :
elif ! gcc -O2 -o "$probe" "$probe_src" -lva -lva-x11 -lX11 -ldl -lm 2>"$work/probe-build.log"; then
    fail "e) the probe did not build: $(tail -1 "$work/probe-build.log")"
elif [ -z "$display" ]; then
    unmet "e) no DISPLAY: the import needs the session's EGL display (run this in the desktop's terminal)"
else
    timeout 120 "$probe" all >"$work/ff-import.log" 2>&1
    status=$?
    evidence "$work/ff-import.log"
    verdict=$(grep -m1 '^VERDICT' "$work/ff-import.log" | cut -d' ' -f2-)
    if [ -z "$verdict" ]; then
        fail "e) the probe gave no verdict (status $status): see $work/ff-import.log"
    elif [ "$status" -eq 0 ]; then
        pass "e) the decoded frame's import works in both shapes: $verdict"
    else
        fail "e) the decoded frame's import fails in $(echo "$verdict" | grep -o 'FAIL' | wc -l) of its two shapes: $verdict"
        warn "   self = this process (mpv's and Chrome's shape), cross = a second process (Firefox's). A cross FAIL with"
        warn "   'EGL_BAD_MATCH' is the import being refused: no producer in the session answered (README, round 102)."
    fi
    echo "   log: $work/ff-import.log"
fi

echo
manual video/picture "the video on the screen: it plays smoothly, no tearing, lip sync within a frame (a human watches 10 s of it)"
if [ "$failures" -eq 0 ]; then
    echo "${green}All checks passed.${plain} Attach this output and ~/cbt/chrome.log."
else
    echo "${red}$failures check(s) failed.${plain} Attach this output and the logs it names."
fi
exit "$failures"
