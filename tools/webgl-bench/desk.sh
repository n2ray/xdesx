#!/bin/bash
# Round 109/111: WebGL performance between the two Vulkan drivers - the desktop run.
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
#   chrome/            fps.log (the page's beacons), chrome.log (--v=1 stderr), windows.txt, gpu.txt,
#                      path.txt, ps.txt
#   firefox/           fps.log, firefox.err (the page's own console lines are in it), firefox-moz.log,
#                      windows.txt, console.txt, ps.txt
#
# The logger picks a free port and serves the page from it; the page beacons back to the port that
# served it, so the two cannot disagree about the number.
#
# The numbers the report needs come from fps.log's "ev=done" line per browser: fb, scene, copy, small
# and clear phase ms, from which gpu_ms ~ ms(fb), path_ms ~ ms(clear), handoff_ms ~ ms(scene) - ms(fb)
# and canvas-own ~ ms(scene) - ms(copy).

set -u

DIR="$HOME/cbt/r109"
STAMP=$(date +%Y%m%d-%H%M%S)
RUN="$DIR/out/$STAMP"
PORT=""                   # picked free at logger start: a stale logger must not be the measurement
URL=""
START_SECONDS=85          # browser start + 42 s of page (2 s warmup + 5 x 8 s phases) + slack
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
    # shell's: xdesx-launch is one the session always has.
    local pid
    pid=$(pgrep -f 'xdesx-launch' 2>/dev/null | head -1)
    [ -n "$pid" ] || { echo "(no xdesx-launch process)"; return; }
    tr '\0' '\n' <"/proc/$pid/environ" 2>/dev/null |
        grep -E '^(XDESX_|XDESX_|VK_|MESA_|LIBGL_|LIBVA_|vblank_mode|TU_DEBUG|ZINK_)' | sort
}

cmd_facts() {
    {
        echo "# $STAMP"
        echo "kernel: $(uname -srm)"
        echo "image: $(cat /etc/xdesx/image 2>/dev/null | head -2 | tr '\n' ' ')"
        echo "display: DISPLAY=${DISPLAY:-<unset>}"
        echo "driver (this shell): $(driver_name)"
        echo "renderer: $(eglinfo -B -p surfaceless 2>/dev/null | grep -m1 'OpenGL core profile renderer')"
        echo "mesa: $(eglinfo -B -p surfaceless 2>/dev/null | grep -m1 'OpenGL core profile version')"
        echo
        echo "## the session's own environment (from pid $(pgrep -f xdesx-launch | head -1))"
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
# The port has to be one nothing holds: a logger left behind by an earlier run answers on a fixed port
# and the beacons go to it, which looks exactly like a page that never reported.
free_port() {
    python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
}

start_logger() {
    pkill -f "$DIR/logger.py" 2>/dev/null
    PORT=$(free_port)
    if [ -z "$PORT" ]; then
        say "RESULT logger FAIL could not pick a free port (python3 missing?)"
        return 1
    fi
    URL="http://127.0.0.1:$PORT/bench.html"
    python3 "$DIR/logger.py" "$DIR" "$PORT" "$RUN/fps.log" >"$RUN/logger.out" 2>&1 &
    LOGGER_PID=$!
    sleep 1
    if ! kill -0 "$LOGGER_PID" 2>/dev/null; then
        say "RESULT logger FAIL it did not stay up on port $PORT ($RUN/logger.out)"
        LOGGER_PID=""
        return 1
    fi
    if ! curl -sf -o /dev/null "$URL"; then
        say "RESULT logger FAIL $URL does not answer ($RUN/logger.out)"
        stop_logger
        return 1
    fi
    say "INFO logger port $PORT"
    return 0
}

stop_logger() {
    [ -n "$LOGGER_PID" ] && kill "$LOGGER_PID" 2>/dev/null
    pkill -f "$DIR/logger.py" 2>/dev/null
    LOGGER_PID=""
}

# Every mapped top-level window with its name and class, once a second. Two channels are visible here:
# the page's own fps in the title, and - if the page never got that far - the window that does exist and
# what it calls itself (Firefox's first run and its tabs are another stream's business, not ours to
# guess at: this file says what was on screen).
watch_windows() {
    local out=$1 pid=$2
    while kill -0 "$pid" 2>/dev/null; do
        {
            printf '# %s\n' "$(date +%H:%M:%S)"
            local id
            for id in $(xwininfo -root -children 2>/dev/null | sed -n 's/^ *\(0x[0-9a-f]*\) .*/\1/p' | head -8); do
                printf '  %s %s %s\n' "$id" \
                    "$(xprop -id "$id" _NET_WM_NAME WM_NAME 2>/dev/null | head -1 | cut -c1-140)" \
                    "$(xprop -id "$id" WM_CLASS 2>/dev/null | head -1 | cut -c1-60)"
            done
        } >>"$out"
        sleep 1
    done
}

run_browser() {
    local kind=$1
    local dir="$RUN/$kind"
    local driver
    driver=$(driver_name)
    local url
    local pid watchdog

    mkdir -p "$dir"
    : >"$dir/windows.txt"
    : >"$dir/fps.log"

    start_logger || return

    url="$URL#run=$kind-$driver"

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
            # A new profile opens its own first-run surfaces (about:welcome, the import wizard) in
            # tabs of their own, and a background tab gets no animation frames at all: the page would
            # then never report, with nothing to say why.  Everything here keeps our tab the only one.
            [ -f "$prof/prefs.js" ] || cat >"$prof/prefs.js" <<'PREFS'
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.aboutwelcome.enabled", false);
user_pref("browser.aboutwelcome.didSeeFinal", true);
user_pref("browser.messaging-system.whatsNewPanel.enabled", false);
user_pref("browser.startup.page", 0);
user_pref("browser.startup.homepage", "about:blank");
user_pref("browser.startup.homepage_override.mstone", "ignore");
user_pref("startup.homepage_welcome_url", "about:blank");
user_pref("startup.homepage_welcome_url.additional", "");
user_pref("browser.newtabpage.enabled", false);
user_pref("browser.newtab.preload", false);
user_pref("browser.sessionstore.resume_from_crash", false);
user_pref("browser.sessionstore.resume_session_once", false);
user_pref("browser.tabs.warnOnClose", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("toolkit.telemetry.reportingpolicy.firstRun", false);
user_pref("app.update.auto", false);
user_pref("gfx.webrender.software", false);
user_pref("layers.acceleration.force-enabled", true);
user_pref("media.hardware-video-decoding.enabled", false);
user_pref("devtools.console.stdout.content", true);
user_pref("layers.acceleration.disabled", false);
PREFS
            MOZ_LOG="gfx:5,Widget:4,DMABUF:5" MOZ_LOG_FILE="$dir/firefox-moz.log" \
                setsid firefox --new-instance --no-remote --profile "$prof" \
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
    local done_line path gpu scene small clear copy draw win
    done_line=$(grep -m1 'ev=done' "$dir/fps.log")
    if [ -n "$done_line" ]; then
        scene=$(printf '%s' "$done_line" | sed -n 's/.*scene_ms=\([0-9.]*\).*/\1/p')
        small=$(printf '%s' "$done_line" | sed -n 's/.*small_ms=\([0-9.]*\).*/\1/p')
        clear=$(printf '%s' "$done_line" | sed -n 's/.*clear_ms=\([0-9.]*\).*/\1/p')
        copy=$(printf '%s' "$done_line" | sed -n 's/.*copy_ms=\([0-9.]*\).*/\1/p')
        path=$(printf '%s' "$done_line" | sed -n 's/.*path_ms=\([0-9.]*\).*/\1/p')
        gpu=$(printf '%s' "$done_line" | sed -n 's/.*gpu_ms=\([0-9.]*\).*/\1/p')
        draw=$(printf '%s' "$done_line" | sed -n 's/.*draw_ms=\([0-9.]*\).*/\1/p')
        win=$(printf '%s' "$done_line" | sed -n 's/.*win=\([0-9x]*\).*/\1/p')
        say "RESULT $kind $driver scene_ms=$scene copy_ms=$copy small_ms=$small clear_ms=$clear path_ms=$path gpu_ms=$gpu canvas_own_ms=$draw win=$win ($dir/fps.log)"
    else
        # Say which channel is missing, and what the window was: a run that reports nothing has to
        # name the reason itself.
        local starts
        starts=$(grep -c 'ev=start' "$dir/fps.log" 2>/dev/null || true)
        say "RESULT $kind $driver FAIL no done beacon (start beacons: ${starts:-0}; windows: $(grep -o '"[^"]*"' "$dir/windows.txt" 2>/dev/null | sort -u | head -4 | tr '\n' ' '); see $dir/)"
    fi

    stop_logger
}

# ---- what each browser's own log says about the frame path -----------------------------------
cmd_logs() {
    local c="$RUN/chrome/chrome.log" f="$RUN/firefox/firefox.err"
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
            echo
            echo "## Chrome: the page's beacons as the browser sent them (the URL says which port)"
            grep -ao 'http://127.0.0.1:[0-9]*/log?run=[^&]*' "$c" | sort -u | head -3
        } >"$RUN/chrome/path.txt" 2>&1
        local n
        n=$(sed -n 's/^\([0-9]\+\)$/\1/p' "$RUN/chrome/path.txt" | head -1)
        say "INFO chrome-path $n shared-image lines; the first ones in $RUN/chrome/path.txt"
    fi
    if [ -f "$f" ]; then
        {
            echo "## Firefox: the page's own console lines (devtools.console.stdout.content)"
            grep -a 'r109 ' "$f" | head -20
            echo
            echo "## Firefox: what the console was told, if it was not the page"
            grep -aiE 'error|failed|refus|cannot|not support' "$f" | head -20
        } >"$RUN/firefox/console.txt" 2>&1
        say "INFO firefox-console $(grep -ac 'r109 ' "$RUN/firefox/console.txt") page lines; the first ones in $RUN/firefox/console.txt"
    fi
    local m="$RUN/firefox/firefox-moz.log"
    if [ -f "$m" ]; then
        {
            echo "## Firefox: the compositor and the surface"
            grep -aE 'RenderCompositor|CompositorOGL|SharedSurface|GLContextEGL|GLContextProviderEGL|EGLConfig|WebRender' "$m" | head -20
            echo
            echo "## Firefox: DMABUF and readback"
            grep -aicE 'DMABUF|readback|ReadPixels|SharedSurf' "$m"
            grep -aiE 'DMABUF|readback|ReadPixels|SharedSurf' "$m" | head -20
        } >"$RUN/firefox/path.txt" 2>&1
        say "INFO firefox-path $(grep -acE 'DMABUF|readback|ReadPixels|SharedSurf' "$m" 2>/dev/null) surface lines; the first ones in $RUN/firefox/path.txt"
    fi
}

# ---- what the browser itself says the GPU can do ---------------------------------------------
# The GPU process' own answer, which the --v=1 log does not carry: canvas and compositing both
# hardware-accelerated or not, and the GL strings behind it.  Headless, so it costs no window and
# takes a few seconds; it runs in this session, so it is this driver's answer.
cmd_gpuinfo() {
    local out="$RUN/chrome/gpu.txt" prof="$RUN/chrome/gpu-profile"
    command -v google-chrome-stable >/dev/null 2>&1 || return
    mkdir -p "$prof"
    timeout 60 google-chrome-stable --no-sandbox --headless=new --ozone-platform=x11 \
        --use-gl=angle --use-angle=gl --user-data-dir="$prof" \
        --no-first-run --no-default-browser-check --disable-dev-shm-usage \
        --dump-dom chrome://gpu >"$out.raw" 2>"$out.err"
    {
        echo "# headless=new with --use-angle=gl in this session: read the GL_RENDERER line first - zink"
        echo "# here means the answer is this driver's, SwiftShader means it is not"
        sed -n 's/<[^>]*>//gp' "$out.raw" 2>/dev/null | sed 's/^ *//;s/ *$//' | grep -v '^$' |
            grep -A2 -iE '^(Canvas|Compositing|WebGL|WebGL2|Video Decode|Rasterization|Vulkan|OpenGL)$' |
            head -40
        echo
        grep -aoE 'GL_RENDERER[^<"]*|ANGLE \([^)]*\)' "$out.raw" 2>/dev/null | sort -u | head -5
    } >"$out" 2>&1
    local canvas
    canvas=$(grep -A1 -i '^Canvas$' "$out" | tail -1)
    say "INFO chrome-gpu canvas: ${canvas:-unread}; $out"
}

# ---- main -----------------------------------------------------------------------------------
case "${1:-all}" in
    facts)   cmd_facts ;;
    driver)  cmd_driver ;;
    chrome)  cmd_facts; run_browser chrome; cmd_logs; cmd_gpuinfo ;;
    firefox) cmd_facts; run_browser firefox; cmd_logs ;;
    all)
        cmd_facts
        cmd_driver
        run_browser chrome
        cmd_gpuinfo
        cmd_logs
        run_browser firefox
        ;;
    *)
        echo "usage: $0 [all|facts|driver|chrome|firefox]" >&2
        exit 2
        ;;
esac

say "INFO done: $RUN"
printf '\n%s\n' "----- summary.txt -----"
cat "$SUMMARY"
