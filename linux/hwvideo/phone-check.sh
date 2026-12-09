#!/bin/bash
# What a phone has to answer for hardware video decoding: run it in the Ubuntu desktop's own terminal (not over SSH:
# the session's environment and the X display are what it tests). It installs nothing and changes nothing; it opens
# windows, plays eight seconds of video and closes them again.
#
#   a) EGL on X11 has a GPU renderer, not llvmpipe: the DRI3 device an X client gets is a real GPU.
#   b) DRI3 is there and DRI3Open hands a client a file descriptor - the call this X server answered BadMatch.
#   c) mpv decodes on the phone's decoder: VA-API, no fallback, drawn through EGL - and stays alive. A segfault after
#      "Using hardware decoding" is a failure, not a pass: the frame's import is where it dies.
#   d) Chrome with the GPU node named decodes every stream in hardware, drops almost nothing, keeps its GPU process.
#      A frame that decodes but cannot become a GL texture is named as such: those frames go through the CPU, which is
#      where a whole core of CPU and the dropped frames come from (linux/hwvideo/hwvideo-debug.sh names the call).
#   e) The same Chrome without the node: the phone's GPU found the way a Linux program finds one - /dev/dri/renderD128,
#      which Burrow presents for the KGSL device with the sysfs PCI identity Chrome's GPU scan and libdrm both read.
#
# Needs: ~/cbt/v.mp4 (1080p H.264) and ~/cbt/t.html, which logs "HWDEC <codec> <true|false>" and
# "VIDEO total <N> dropped <M>" when it is opened as file://$HOME/cbt/t.html#video.
set -u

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
evidence() { sed -e 's/^/     /' "$@"; }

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
[ -r "$HOME/cbt/t.html" ] || warn "$HOME/cbt/t.html is missing: d) and e) will report no HWDEC lines"

[ -n "$display" ] || warn "DISPLAY is not set: run this in the desktop's terminal, not from SSH"

echo "XDesk phone check - DISPLAY=${display:-(unset)}"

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
        warn "a) GLX only, GPU renderer: $(echo "$renderer" | head -1)"
        warn "   EGL was not asked: sudo apt install mesa-utils-extra (eglinfo, es2_info)"
    else
        pass "a) GPU renderer: $(echo "$renderer" | head -1)"
    fi
fi

# b) DRI3, and a DRI3Open that answers with a descriptor. The test is ctypes on libxcb and libxcb-dri3, both of which
# Ubuntu has (no xcffib, no python-xlib, nothing to install); it reports the node the descriptor is for, which is
# /dev/kgsl-3d0 when the server opens the phone's GPU and the same node xdesk-libdrm answers "kgsl" for.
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
    warn "python3 is missing (xdesk-core installs it): DRI3Open not tested"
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
    warn "mpv is missing: sudo apt install mpv"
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
        if grep -qiE 'using software decoding|falling back|Falling back' "$mpv_log"; then
            fail "c) hardware decoding started and then fell back: $(grep -iE 'software decoding|falling back' "$mpv_log" | head -1)"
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

# d) Chrome, told where the GPU node is: the path that has to work. Same flags as e) but for the node.
chrome=$(command -v google-chrome-stable || command -v google-chrome || command -v chromium)
ticks() {   # CPU ticks of every process of one Chrome profile
    local total=0 pid value
    for pid in $(pgrep -f -- "$1" 2>/dev/null); do
        [ -r "/proc/$pid/stat" ] || continue
        value=$(awk '{print $14 + $15}' "/proc/$pid/stat" 2>/dev/null) || continue
        total=$((total + ${value:-0}))
    done
    echo "$total"
}
chrome_run() {  # $1 log, extra arguments after it; prints the CPU percentage of the 15 s window
    local log=$1 profile pidfile launcher before after held tck
    shift
    profile=$(mktemp -d "$work/profile.XXXXXX")
    profiles+=("$profile")
    pidfile=$profile/pid
    # A session of its own, so that everything Chrome starts shares one process group: its GPU process and its helpers
    # do not carry --user-data-dir, but they do inherit the group, and that is what cleanup signals. timeout runs the
    # browser in that same group (--foreground: it does not make one of its own), and is only there for a browser that
    # hung before the window below ended.
    # 20 s of page: 5 s for the browser to start and load, then a 15 s window in which CPU time and frames are counted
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
    held=$(( (after - before) * 100 / (tck * 15) ))
    echo "$held"
}
hwdec_lines() { grep -oE 'HWDEC [A-Za-z0-9._-]+ (true|false)' "$1" | sort -u; }
video_line() { grep -oE 'VIDEO total [0-9]+ dropped [0-9]+' "$1" | tail -1; }
if [ -z "$chrome" ]; then
    warn "no Chrome or Chromium: sudo apt install google-chrome-stable"
else
    echo
    echo "d) $chrome, --hardware-video-device-path=/dev/kgsl-3d0, 20 s"
    hw_log=$work/chrome-hw.log
    held=$(chrome_run "$hw_log" --hardware-video-device-path=/dev/kgsl-3d0)
    decodes=$(hwdec_lines "$hw_log")
    video=$(video_line "$hw_log")
    echo "   CPU: $held % of one core"
    renderer=$(grep -oE '"RENDERER [^"]+' "$hw_log" | head -1)
    [ -n "$renderer" ] && echo "   ${renderer#\"}"
    [ -n "$decodes" ] && echo "$decodes" | evidence
    [ -n "$video" ] && echo "   $video"
    problems=0
    # The frame the decoder produced is a dma-buf, and Chrome has to turn it into a GL texture once per frame to draw
    # it. When it cannot, it composites that frame through the CPU instead: that is where the dropped frames and the
    # whole core of CPU come from, and the lines below are the reason. hwvideo-debug.sh names the call that refuses.
    representations=$(grep -c 'OzoneImageBacking::ProduceSkiaGanesh failed to create GL representation' "$hw_log" 2>/dev/null)
    # What the driver was asked for, and therefore which of Chrome's two paths ran: with GL on X11 it takes the
    # AR24 (BGRA) route - a VA_RT_FORMAT_RGB32 surface per frame, filled by the driver's VPP - because its X11
    # binding takes BGRA/BGRX pixmaps only. NV12 straight through needs EGL_EXT_image_dma_buf_import, which ANGLE's
    # GLX backend does not have (native_pixmap_egl_x11_binding.cc, GetNativePixmapSupportType).
    argb=$(grep -c 'create surfaces format=0x20000' "$hw_log" 2>/dev/null)
    vpp=$(grep -c 'begin picture context=.* target=' "$hw_log" 2>/dev/null)
    [ "${argb:-0}" -gt 0 ] && echo "   the decoder was asked for ARGB: $argb VA_RT_FORMAT_RGB32 surface(s), $vpp picture(s)"
    if [ "${representations:-0}" -gt 0 ]; then
        fail "d) every frame failed to become a GL texture ($representations times): the video runs through the CPU"
        grep -m1 'incompatible backing' "$hw_log" | sed -e 's/^/     /'
        warn "   which call refuses, and what the frame is: linux/hwvideo/hwvideo-debug.sh"
        problems=1
    fi
    [ -n "$decodes" ] || { fail "d) no HWDEC line: the page did not run, or it is not at $page"; problems=1; }
    if [ -n "$decodes" ] && echo "$decodes" | grep -q false; then
        fail "d) not every stream decoded in hardware: $(echo "$decodes" | grep false | tr '\n' ' ')"; problems=1
    fi
    if [ -n "$video" ]; then
        total=$(echo "$video" | awk '{print $3}'); dropped=$(echo "$video" | awk '{print $5}')
        # 1 % of the frames: 1080p60 over 20 s is 1200 frames, so one frame in a hundred is the line
        if [ "$total" -eq 0 ]; then
            fail "d) $video"; problems=1
        elif [ $((dropped * 100)) -ge "$total" ]; then
            fail "d) more than 1 % of the frames dropped: $video"; problems=1
        fi
    else
        fail "d) no VIDEO line from the page"; problems=1
    fi
    for line in 'GPU process exited' 'SharedImageBackingFactory' 'GPU process is not responding'; do
        if grep -qi -- "$line" "$hw_log"; then
            fail "d) the GPU stack broke: $(grep -i -- "$line" "$hw_log" | head -1)"; problems=1
        fi
    done
    [ "$problems" -eq 0 ] && pass "d) hardware decoding on the named node, $(echo "$decodes" | grep -c true) stream(s) in hardware"
    echo "   log: $hw_log"
    cp "$hw_log" "$HOME/cbt/chrome-hw.log" 2>/dev/null && echo "   kept: ~/cbt/chrome-hw.log"

    # e) The same without the node: what a user gets. Chrome links its own libdrm and enumerates /dev/dri itself, so this
    # is the check that the node Burrow presents is found and is the phone's decoder - no flag, no per-application setting.
    # Its own GPU scan has to name the same device: Chrome compares the two, and that comparison is why libpci3 is a
    # dependency (ANGLE's PCI scan reads the same sysfs tree libdrm does; without it the scan is Vulkan's, whose 32-bit
    # device id no PCI device can carry).
    echo
    echo "e) the same without --hardware-video-device-path"
    no_log=$work/chrome-nohw.log
    held=$(chrome_run "$no_log")
    decodes=$(hwdec_lines "$no_log")
    video=$(video_line "$no_log")
    echo "   CPU: $held % of one core"
    [ -n "$decodes" ] && echo "$decodes" | evidence
    [ -n "$video" ] && echo "   $video"
    reasons=$(grep -iE 'drmGetDevices2|drm device|no VA-API|VA-API is disabled|vaapi.*(fail|error)|gbm|Could not find SharedImageBackingFactory' \
        "$no_log" | head -6)
    if [ -n "$reasons" ]; then
        echo "   why:"; echo "$reasons" | evidence
    else
        warn "e) the log names no device: $(wc -l <"$no_log") lines, see $no_log"
    fi
    if [ -z "$decodes" ] || echo "$decodes" | grep -q false; then
        fail "e) no hardware decoding without the node: discovery did not find the phone's decoder"
        if ! test -e /usr/lib/aarch64-linux-gnu/libpci.so.3; then
            warn "   libpci3 is missing: Chrome's GPU scan falls back to Vulkan, whose device id cannot be a PCI one, so"
            warn "   the device libdrm reports never matches it (xdesk-core depends on libpci3 for this)"
        fi
        warn "   the node has to be there: ls -l /dev/dri, cat /sys/dev/char/226:128/device/uevent"
    else
        pass "e) hardware decoding without the node: discovery finds the phone's decoder ($(echo "$decodes" | grep -c true) stream(s) in hardware)"
    fi
    cp "$no_log" "$HOME/cbt/chrome-nodevice.log" 2>/dev/null && echo "   kept: ~/cbt/chrome-nodevice.log"
fi

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All checks passed.${plain} Attach this output and ~/cbt/chrome-hw.log."
else
    echo "${red}$failures check(s) failed.${plain} Attach this output and the logs it names."
fi
exit "$failures"
