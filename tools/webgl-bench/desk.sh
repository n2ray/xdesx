#!/bin/bash
# Round 109: WebGL performance between the two Vulkan drivers - the desktop run.
#
# Run it in the desktop's terminal, in the driver session to measure (Settings > Linux > Vulkan
# driver), with the external 2560x1600 monitor as the desktop.  It asks nothing, restarts nothing and
# kills only the browsers it started itself.  Nothing here may be run over SSH: the browsers need the
# session's X display.
#
#   bash ~/cbt/r109/desk.sh            # all of it: facts, the driver-only bench, Chrome, Firefox
#   bash ~/cbt/r109/desk.sh facts      # only what the session is (fast, no browser)
#   bash ~/cbt/r109/desk.sh driver     # only the driver-only bench (no browser, no display needed)
#   bash ~/cbt/r109/desk.sh chrome     # only Chrome
#   bash ~/cbt/r109/desk.sh firefox    # only Firefox
#
# What it writes, in ~/cbt/r109/out/<stamp>/:
#   summary.txt        one RESULT line per measurement; read this first
#   facts.txt          the session: driver, Mesa, X, screen, extensions, browsers
#   driver.txt         glbench2 through both drivers from this one session (no window)
#   chrome/            fps.log (the page's beacons), chrome.log (--v=1 stderr), windows.txt, ps.txt
#   firefox/           fps.log, firefox-moz.log (MOZ_LOG), windows.txt, ps.txt
#
# The four numbers the report needs come from fps.log's "ev=done" line per browser: scene, small and
# clear phase fps, from which path_ms ~ 1000/clear and gpu_ms ~ 1000/scene - 1000/clear.

set -u

DIR="$HOME/cbt/r109"
STAMP=$(date +%Y%m%d-%H%M%S)
RUN="$DIR/out/$STAMP"
PORT=8791
URL="http://127.0.0.1:$PORT/bench.html"
START_SECONDS=70          # browser start + 34 s of page (2 s warmup + 4 x 8 s phases) + slack
LOGGER_PID=""

mkdir -p "$RUN"
SUMMARY="$RUN/summary.txt"
: >"$SUMMARY"

say() { printf '%s\n' "$*"; printf '%s\n' "$*" >>"$SUMMARY"; }

# ---- the session's driver, as every program of it sees it ------------------------------------
driver_name() {
    # eglinfo asks the same question the browsers' GL stack asks, from this shell's environment.
    local line
    line=$(eglinfo -B -p surfaceless 2>/dev/null | grep -m1 'OpenGL core profile renderer')
    case "$line" in
        *QUALCOMM_PROPRIETARY*) echo "vendor" ;;
        *MESA_TURNIP*)          echo "turnip" ;;
        *llvmpipe*|*softpipe*)  echo "software" ;;
        *)                      echo "unknown" ;;
    esac
}

session_env() {
    # The environment of a program the session started, so the answer is the session's and not this
    # shell's: xdesk-launch is one the session always has.
    local pid
    pid=$(pgrep -f 'xdesk-launch' 2>/dev/null | head -1)
    [ -n "$pid" ] || { echo "(no xdesk-launch process)"; return; }
    tr '\0' '\n' <"/proc/$pid/environ" 2>/dev/null |
        grep -E '^(XDESX_|XDESK_|VK_|MESA_|LIBGL_|LIBVA_|vblank_mode|TU_DEBUG|ZINK_)' | sort
}

cmd_facts() {
    {
        echo "# $STAMP"
        echo "kernel: $(uname -srm)"
        echo "image: $(cat /etc/xdesk/image 2>/dev/null | head -2 | tr '\n' ' ')"
        echo "display: DISPLAY=${DISPLAY:-<unset>}"
        echo "driver (this shell): $(driver_name)"
        echo "renderer: $(eglinfo -B -p surfaceless 2>/dev/null | grep -m1 'OpenGL core profile renderer')"
        echo "mesa: $(eglinfo -B -p surfaceless 2>/dev/null | grep -m1 'OpenGL core profile version')"
        echo
        echo "## the session's own environment (from pid $(pgrep -f xdesk-launch | head -1))"
        session_env
        echo
        echo "## X"
        xdpyinfo 2>/dev/null | grep -E 'dimensions|depth of root|version number|vendor string' | sed 's/^ *//'
        xrandr --current 2>/dev/null | grep -E '^Screen| connected|current' | sed 's/^ *//'
        echo "extensions: $(xdpyinfo 2>/dev/null | sed -n '/number of extensions/,/default screen number/p' | tr -s ' \t' '\n' | grep -xE 'DRI3|Present|MIT-SHM|XFIXES|SYNC|DRI2|XInputExtension' | sort -u | tr '\n' ' ')"
        echo "dri3: $(xdpyinfo 2>/dev/null | awk '/DRI3$/,/^[A-Za-z]/' | head -4 | tr '\n' ' ')"
        echo "_XDESX_FRAME_CAP: $(xprop -root _XDESX_FRAME_CAP 2>/dev/null | head -1)"
        echo "root window: $(xwininfo -root 2>/dev/null | grep -E 'Width|Height' | tr -d ' ' | tr '\n' ' ')"
        echo
        echo "## browsers"
        # shellcheck disable=SC2046
        google-chrome-stable --version 2>/dev/null | head -1
        firefox --version 2>/dev/null | head -1
        echo
        echo "## the page and the probes"
        ls -l "$DIR"/bench.html "$DIR"/logger.py "$DIR"/glbench2 "$DIR"/gbm-export-probe 2>/dev/null
    } >"$RUN/facts.txt" 2>&1

    say "INFO session: $(sed -n 's/^driver (this shell): //p' "$RUN/facts.txt") driver, $(sed -n 's/^renderer: //p' "$RUN/facts.txt")"
    say "INFO screen: $(sed -n 's/^root window: //p' "$RUN/facts.txt")"
}

# ---- the driver's own frame time, with no browser and no window ------------------------------
cmd_driver() {
    local bin="$DIR/glbench2"
    if [ ! -x "$bin" ]; then
        say "RESULT driver SKIP $bin is missing (build: gcc -O2 -Iinc $DIR/glbench2.c -o $bin -l:libEGL.so.1 -l:libGLESv2.so.2 -lm)"
        return
    fi
    {
        echo "## this session's driver ($(driver_name))"
        EGL_PLATFORM=surfaceless "$bin" 2560 1600 2>&1 | grep -vE '^library "'
        echo
        echo "## the other driver, from the same session (Mesa's freedreno ICD, no vendor environment)"
        env -u VK_DRIVER_FILES -u VK_ICD_FILENAMES -u XDESX_VENDOR_VULKAN -u LD_LIBRARY_PATH \
            -u VK_LAYER_PATH -u VK_INSTANCE_LAYERS -u XDESX_AHB_WSI \
            EGL_PLATFORM=surfaceless "$bin" 2560 1600 2>&1 | grep -vE '^library "'
    } >"$RUN/driver.txt" 2>&1

    local a b
    a=$(awk '/fill  1quad/ {f=$0} /^draws_/ {d=$0} END {printf "%s; %s", f, d}' "$RUN/driver.txt")
    say "RESULT driver-session $(driver_name) $a ($RUN/driver.txt)"
    b=$(awk '/^## the other driver/ {s=2} s==2 && /fill  1quad/ {f=$0} s==2 && /^draws_/ {d=$0} END {printf "%s; %s", f, d}' "$RUN/driver.txt")
    say "RESULT driver-other $b ($RUN/driver.txt)"
}

# ---- the logger, the page's beacons ----------------------------------------------------------
start_logger() {
    pkill -f "logger.py $DIR" 2>/dev/null
    python3 "$DIR/logger.py" "$DIR" "$PORT" "$RUN/fps.log" >"$RUN/logger.out" 2>&1 &
    LOGGER_PID=$!
    sleep 1
    if ! curl -sf -o /dev/null "$URL"; then
        say "RESULT logger FAIL $URL does not answer ($RUN/logger.out)"
        return 1
    fi
    return 0
}

stop_logger() {
    [ -n "$LOGGER_PID" ] && kill "$LOGGER_PID" 2>/dev/null
    pkill -f "logger.py $DIR" 2>/dev/null
    LOGGER_PID=""
}

# The window's title, once a second: the page's own fps, independent of the beacon path, and proof
# that the window was mapped at the geometry the run assumed.
watch_windows() {
    local out=$1 pid=$2
    while kill -0 "$pid" 2>/dev/null; do
        printf '%s ' "$(date +%H:%M:%S)" >>"$out"
        xwininfo -root -tree 2>/dev/null | grep -E '"r109 ' | head -3 >>"$out"
        sleep 1
    done
}

run_browser() {
    local kind=$1
    local dir="$RUN/$kind"
    local driver
    driver=$(driver_name)
    local url="$URL#run=$kind-$driver"
    local pid watchdog

    mkdir -p "$dir"
    : >"$dir/windows.txt"
    : >"$dir/fps.log"

    start_logger || return

    case "$kind" in
        chrome)
            setsid google-chrome-stable --no-sandbox \
                --user-data-dir="$dir/profile" --no-first-run --no-default-browser-check \
                --enable-logging=stderr --v=1 --disable-dev-shm-usage \
                --disable-background-timer-throttling --disable-renderer-backgrounding \
                --disable-backgrounding-occluded-windows \
                --window-position=0,0 --window-size=2560,1600 \
                "$url" >/dev/null 2>"$dir/chrome.log" &
            pid=$!
            ;;
        firefox)
            local prof="$dir/profile"
            mkdir -p "$prof"
            [ -f "$prof/prefs.js" ] || cat >"$prof/prefs.js" <<'PREFS'
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.aboutwelcome.enabled", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("toolkit.telemetry.reportingpolicy.firstRun", false);
user_pref("browser.sessionstore.resume_from_crash", false);
user_pref("browser.tabs.warnOnClose", false);
user_pref("gfx.webrender.software", false);
user_pref("layers.acceleration.force-enabled", true);
user_pref("media.hardware-video-decoding.enabled", false);
PREFS
            MOZ_LOG="gfx:5,Widget:4,DMABUF:5" MOZ_LOG_FILE="$dir/firefox-moz.log" \
                setsid firefox --new-instance --profile "$prof" \
                --width 2560 --height 1600 "$url" >/dev/null 2>"$dir/firefox.err" &
            pid=$!
            ;;
        *)
            say "RESULT $kind FAIL unknown browser"
            return
            ;;
    esac

    sleep 2
    {
        echo "## at start (pid $pid)"
        ps -eo pid,ppid,pcpu,rss,args | grep -E "chrome|firefox" | grep -v grep
    } >"$dir/ps-start.txt" 2>&1

    watch_windows "$dir/windows.txt" "$pid" &
    watchdog=$!

    sleep "$START_SECONDS"

    {
        echo "## before it is killed"
        ps -eo pid,ppid,pcpu,rss,args | grep -E "chrome|firefox" | grep -v grep
    } >"$dir/ps-end.txt" 2>&1

    kill -TERM -"$pid" 2>/dev/null
    sleep 2
    kill -KILL -"$pid" 2>/dev/null
    pkill -f "user-data-dir=$dir" 2>/dev/null
    pkill -f "profile $dir" 2>/dev/null
    kill "$watchdog" 2>/dev/null

    # The beacons this run; the page writes one per phase and one at the end.
    if [ -s "$RUN/fps.log" ]; then
        grep "run=$kind-" "$RUN/fps.log" >"$dir/fps.log"
    fi

    # One line the report can quote, computed from the page's own numbers.
    local done_line path gpu scene small clear
    done_line=$(grep -m1 'ev=done' "$dir/fps.log")
    if [ -n "$done_line" ]; then
        scene=$(printf '%s' "$done_line" | sed -n 's/.*scene_ms=\([0-9.]*\).*/\1/p')
        small=$(printf '%s' "$done_line" | sed -n 's/.*small_ms=\([0-9.]*\).*/\1/p')
        clear=$(printf '%s' "$done_line" | sed -n 's/.*clear_ms=\([0-9.]*\).*/\1/p')
        path=$(printf '%s' "$done_line" | sed -n 's/.*path_ms=\([0-9.]*\).*/\1/p')
        gpu=$(printf '%s' "$done_line" | sed -n 's/.*gpu_ms=\([0-9.]*\).*/\1/p')
        say "RESULT $kind $driver scene_ms=$scene small_ms=$small clear_ms=$clear path_ms=$path gpu_ms=$gpu ($dir/fps.log)"
    else
        say "RESULT $kind $driver FAIL no beacon (see $dir/windows.txt and $dir/*.log)"
    fi

    stop_logger
}

# ---- what each browser's own log says about the frame path -----------------------------------
cmd_logs() {
    local c="$RUN/chrome/chrome.log" f="$RUN/firefox/firefox-moz.log"
    if [ -f "$c" ]; then
        {
            echo "## Chrome: the driver it drew with"
            grep -aE 'GL_RENDERER|GL_VENDOR|ANGLE \(|gl_implementation|GpuInit|GLSurface' "$c" | head -12
            echo
            echo "## Chrome: shared images and buffers (the export path)"
            grep -acE 'gbm_wrapper|dma_buf|GpuMemoryBuffer|CreateSharedImage|SharedImageBacking|EGLImage|readback|Readback' "$c"
            grep -aE 'gbm_wrapper|dma_buf|GpuMemoryBuffer|CreateSharedImage|SharedImageBacking|EGLImage|readback|Readback' "$c" | head -20
            echo
            echo "## Chrome: the GPU process"
            grep -aE 'GPU process|gpu_process_host|GpuProcessHost' "$c" | head -8
        } >"$RUN/chrome/path.txt" 2>&1
        local n
        n=$(sed -n 's/^\([0-9]\+\)$/\1/p' "$RUN/chrome/path.txt" | head -1)
        say "INFO chrome-path $n shared-image lines; the first ones in $RUN/chrome/path.txt"
    fi
    if [ -f "$f" ]; then
        {
            echo "## Firefox: the compositor and the surface"
            grep -aE 'RenderCompositor|CompositorOGL|SharedSurface|GLContextEGL|GLContextProviderEGL|EGLConfig|WebRender' "$f" | head -20
            echo
            echo "## Firefox: DMABUF and readback"
            grep -aicE 'DMABUF|readback|ReadPixels|SharedSurf' "$f"
            grep -aiE 'DMABUF|readback|ReadPixels|SharedSurf' "$f" | head -20
        } >"$RUN/firefox/path.txt" 2>&1
        say "INFO firefox-path $(grep -acE 'DMABUF|readback|ReadPixels|SharedSurf' "$f" 2>/dev/null) surface lines; the first ones in $RUN/firefox/path.txt"
    fi
}

# ---- main -----------------------------------------------------------------------------------
case "${1:-all}" in
    facts)   cmd_facts ;;
    driver)  cmd_driver ;;
    chrome)  cmd_facts; run_browser chrome; cmd_logs ;;
    firefox) cmd_facts; run_browser firefox; cmd_logs ;;
    all)
        cmd_facts
        cmd_driver
        run_browser chrome
        run_browser firefox
        cmd_logs
        ;;
    *)
        echo "usage: $0 [all|facts|driver|chrome|firefox]" >&2
        exit 2
        ;;
esac

say "INFO done: $RUN"
printf '\n%s\n' "----- summary.txt -----"
cat "$SUMMARY"
