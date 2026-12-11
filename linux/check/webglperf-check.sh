#!/bin/bash
# Acceptance: the WebGL frame path can be measured, and what each driver offers it is known.
#
#   linux/check/webglperf-check.sh        # in the desktop's terminal or over SSH: it needs no display
#
# a) the benchmark page and its logger answer each other (page served, beacon recorded)
# b) the driver's own frame time through zink, in this session's driver and in Turnip (glbench2)
# c) what GBM can allocate here: a real dma-buf (Turnip) or nothing (the vendor driver, which exports
#    no dma-buf and whose node has no dumb-buffer ioctl) - the reason Chromium's GpuMemoryBuffers are
#    "Software only" in a vendor session
#
# The four numbers themselves are the display's: they come from ~/cbt/r109/desk.sh, which needs the
# desktop's X. This check says whether the instrument works and what the drivers can do.
#
# Exit 0 PASS, 3 all automated items held but the display was not measured, non-zero on FAIL.
set -u

here=$(cd "$(dirname "$0")" && pwd)
tools=$here/../../tools/webgl-bench
dir=$HOME/.xdesk-check-webglperf
failures=0
unsaid=0
port=8792

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }

need() {
    command -v "$1" >/dev/null 2>&1 && return 0
    fail "$2 ($1 is missing)"
    return 1
}

rm -rf "$dir"; mkdir -p "$dir"

# ---- a) the page and the logger ---------------------------------------------------------------
if need python3 "a) the page's logger needs python3" && need curl "a) the check asks the page over loopback with curl"; then
    cp "$tools/bench.html" "$tools/logger.py" "$dir/" 2>/dev/null
    if [ ! -s "$dir/bench.html" ] || [ ! -s "$dir/logger.py" ]; then
        fail "a) $tools/bench.html or logger.py is missing from this tree"
    else
        python3 "$dir/logger.py" "$dir" "$port" "$dir/fps.log" >"$dir/logger.out" 2>&1 &
        logger_pid=$!
        sleep 1
        page=$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$port/bench.html")
        curl -s -o /dev/null "http://127.0.0.1:$port/log?run=check&ev=start"
        sleep 0.3
        kill "$logger_pid" 2>/dev/null
        # The page has to beacon to the port that served it: pinned to one, a logger on any other port
        # hears nothing and the run looks like a browser that never loaded the page.
        if ! grep -q 'location.port' "$dir/bench.html"; then
            fail "a) the page's beacon URL is pinned to a port instead of the one that served it"
        fi
        if [ "$page" = 200 ] && grep -q 'run=check&ev=start' "$dir/fps.log"; then
            pass "a) the page is served and a beacon is recorded ($dir/fps.log)"
        else
            fail "a) the page answered '$page' and the beacon log holds '$(head -1 "$dir/fps.log" 2>/dev/null)' ($dir/logger.out)"
        fi
    fi
fi

# ---- the probes: use the phone's copies, else build them if this image can -------------------------
build() {
    # $1 source, $2 output, $3 extra flags
    [ -x "$dir/$2" ] && return 0
    [ -r "$tools/probes/$1" ] || return 1
    command -v gcc >/dev/null 2>&1 || return 1
    # The image has no EGL/GLES headers; a tree that carries them (an earlier round's ~/cbt/r109/inc)
    # or a -dev package makes the build possible.
    inc=""
    for d in "$HOME/cbt/r109/inc" "$HOME/cbt/inc"; do
        [ -d "$d" ] && inc="-I$d" && break
    done
    # shellcheck disable=SC2086
    gcc -O2 $inc "$tools/probes/$1" -o "$dir/$2" $3 >"$dir/$2.build" 2>&1
}

libs="-l:libEGL.so.1 -l:libGLESv2.so.2 -lm"
if build glbench2.c glbench2 "$libs"; then
    EGL_PLATFORM=surfaceless "$dir/glbench2" 2560 1600 2>/dev/null >"$dir/driver-session.txt"
    session=$(sed -n 's/^renderer=//p' "$dir/driver-session.txt" | head -1)
    if grep -q '^fill' "$dir/driver-session.txt"; then
        pass "b) $(grep '^fill' "$dir/driver-session.txt" | sed 's/  */ /g'), $(grep '^draws' "$dir/driver-session.txt" | sed 's/  */ /g') - $session"
    else
        fail "b) glbench2 ran but printed no frame times ($dir/driver-session.txt)"
    fi
    env -u VK_DRIVER_FILES -u VK_ICD_FILENAMES -u XDESK_VENDOR_VULKAN -u LD_LIBRARY_PATH \
        -u VK_LAYER_PATH -u VK_INSTANCE_LAYERS -u XDESK_AHB_WSI \
        EGL_PLATFORM=surfaceless "$dir/glbench2" 2560 1600 2>/dev/null >"$dir/driver-turnip.txt"
    if grep -q '^fill' "$dir/driver-turnip.txt"; then
        note "b) Turnip from the same session: $(grep '^fill' "$dir/driver-turnip.txt" | sed 's/  */ /g'), $(grep '^draws' "$dir/driver-turnip.txt" | sed 's/  */ /g')"
    else
        note "b) Turnip could not be loaded from this session ($dir/driver-turnip.txt)"
    fi
else
    note "b) glbench2 was not built (no gcc, or no EGL/GLES headers on this image; tools/webgl-bench/README.md has the two commands)"
    unsaid=$((unsaid + 1))
fi

if build gbm-export-probe.c gbm-export-probe "-lgbm"; then
    "$dir/gbm-export-probe" >"$dir/gbm.txt" 2>&1
    if grep -q 'fd=[0-9-]' "$dir/gbm.txt" && ! grep -q 'create FAILED' "$dir/gbm.txt"; then
        pass "c) gbm hands out dma-bufs for Chromium's buffer shapes here ($(sed -n 's/.*fd=\([0-9-]*\).*/fd=\1/p' "$dir/gbm.txt" | head -1))"
    elif grep -q 'create FAILED' "$dir/gbm.txt"; then
        note "c) no shareable buffer here: $(grep -m1 'create FAILED' "$dir/gbm.txt" | sed 's/  */ /g') - Chromium's GpuMemoryBuffers are software bitmaps in this session"
    else
        fail "c) gbm-export-probe printed nothing usable ($dir/gbm.txt)"
    fi
else
    note "c) gbm-export-probe was not built (no gcc or no gbm.h on this image)"
    unsaid=$((unsaid + 1))
fi

# ---- what this check cannot say ---------------------------------------------------------------
note "d) the four numbers (Firefox and Chrome, scene/small/clear ms) are the display's: ~/cbt/r109/desk.sh in the desktop's terminal, once per driver session"
unsaid=$((unsaid + 1))

if [ "$failures" -gt 0 ]; then
    exit 1
fi
if [ "$unsaid" -gt 0 ]; then
    exit 3
fi
exit 0
