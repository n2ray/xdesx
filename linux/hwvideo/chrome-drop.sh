#!/bin/bash
# Where Chrome's 6 % of dropped frames go: measured from inside the session, while it plays.
#
#   bash ~/cbt/chrome-drop.sh          # writes ~/cbt/chrome-drop.txt and prints the same thing
#
# Run it in the desktop's own terminal (it needs DISPLAY and the session's environment). It changes nothing, installs
# nothing, and writes only to ~/cbt and a temporary directory; every browser run uses a throwaway profile.
#
# The runs, one browser per line, on the same clip:
#
#   gears-max    glxgears with no video at all: what the server costs per presented frame on its own. Its window is a
#                client dma-buf (Mesa GLX swap -> DRI3 Present), so this is the Present path with nothing else in it.
#   gears-60     the same, paced to 60 Hz (vblank_mode=1), the cadence the video wants.
#   hw60         Chrome, hardware decode, 1080p clip, 1280x720 window - the failing case (b14: 57 of 891 dropped).
#   hw30         the same at half speed: half the frames, half the imports and half the presents. Drops near 0 mean
#                the cost is per frame; drops that stay mean it is not.
#   sw60         the same with the decoder on the CPU: no client dma-buf at all, so nothing for the server to import.
#                Drops that stay at ~6 % here mean the server's import of the client's image is not what drops them.
#   hw60-small   hardware decode in a 640x400 window: the same 1080p frames imported, a third of the composition.
#
# For each run, from the page's own clock (drop.html):
#   VIDEO  frames the decoder produced, and how many Blink threw away as too old
#   VRF    frames that reached the screen (requestVideoFrameCallback) - the presented cadence
#   RAF    composited frames (requestAnimationFrame) - the compositor's own clock
# and from /proc: per-thread CPU of the X server (user and system time separately), and the browser's own CPU.
#
# The X server's 5-second lines ("N frames in 5.0 seconds = X FPS, m/mm present copies ...") go to logcat, not to its
# stderr, so they are not in here: on the Mac, `adb logcat -d | grep LorieNative` right after this finishes. Each run
# prints its start and end in epoch seconds for that.
set -u

clip=${HWVIDEO_CLIP:-$HOME/cbt/v.mp4}
page=${HWVIDEO_PAGE:-file://$HOME/cbt/drop.html}
out=${1:-$HOME/cbt/chrome-drop.txt}
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-drop.XXXXXX")
hz=$(getconf CLK_TCK 2>/dev/null || echo 100)
profiles=()
groups=()

cleanup() {
    local file group pid
    for file in "${groups[@]:-}"; do
        [ -n "$file" ] || continue
        group=$(cat "$file" 2>/dev/null) || continue
        [ -n "$group" ] && kill -TERM -- "-$group" 2>/dev/null
    done
    sleep 1
    for file in "${groups[@]:-}"; do
        [ -n "$file" ] || continue
        group=$(cat "$file" 2>/dev/null) || continue
        [ -n "$group" ] && kill -KILL -- "-$group" 2>/dev/null
    done
    for pid in $(pgrep -f "xdesx-drop\." 2>/dev/null); do kill -KILL "$pid" 2>/dev/null; done
    [ ${#profiles[@]} -gt 0 ] && rm -rf "${profiles[@]}"
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

say() { printf '%s\n' "$*"; }

[ -r "$clip" ] || { say "no $clip: the runs need the 1080p clip"; exit 1; }
[ -r "${page#file://}" ] || { say "no ${page#file://}: copy drop.html next to the clip"; exit 1; }

# ---- the X server and its threads -------------------------------------------------------------------------------
for p in /proc/[0-9]*; do
    [ -r "$p/cmdline" ] || continue
    case $(tr '\0' ' ' <"$p/cmdline" 2>/dev/null) in
        *xdesx-x11*) XP=${p#/proc/}; break;;
    esac
done
if [ -z "${XP:-}" ]; then
    say "No xdesx-X11 process found: run this in the desktop's terminal, not over SSH."
    exit 1
fi

# "tid utime stime comm" per thread, in jiffies (fields 14/15 come after the parenthesised name)
snapthreads() {
    local d s
    for d in /proc/"$XP"/task/*; do
        s=$(cat "$d/stat" 2>/dev/null) || continue
        s=${s##*) }
        set -- $s
        printf '%s %s %s %s\n' "${d##*/}" "${12}" "${13}" "$(cat "$d/comm" 2>/dev/null)"
    done
}

# utime+stime of every process whose command line contains $1, in jiffies
snapcpu() {
    local p c t total=0
    for p in /proc/[0-9]*; do
        [ -r "$p/cmdline" ] || continue
        c=$(tr '\0' ' ' <"$p/cmdline" 2>/dev/null) || continue
        case $c in *"$1"*) ;; *) continue;; esac
        t=$(awk '{print $14 + $15}' "$p/stat" 2>/dev/null) || continue
        total=$((total + ${t:-0}))
    done
    echo "$total"
}

# delta between two thread snapshots, as "<jiffies> <user> <sys> <comm>", biggest first
threads_delta() {
    awk 'NR==FNR { u[$1] = $2; s[$1] = $3; c[$1] = $4; next }
         { du = $2 - u[$1]; ds = $3 - s[$1]; if (du + ds <= 0) next
           printf "%d %d %d %s\n", du + ds, du, ds, $4 }' "$1" "$2" | sort -rn
}

# threads_delta rendered: seconds of one core, user/system split
threads_report() {
    threads_delta "$1" "$2" | head -4 | awk -v hz="$hz" -v secs="$3" '{
        printf "    %-16s %5.1f%% of a core  user %5.1f%%  sys %5.1f%%\n", $4, 100*$1/(hz*secs), 100*$2/(hz*secs), 100*$3/(hz*secs) }'
}

# ---- the runs ----------------------------------------------------------------------------------------------------
chrome=$(command -v google-chrome-stable || command -v google-chrome || command -v chromium || true)

run_chrome() {          # $1 label, $2 page hash, rest: extra Chrome flags
    local label=$1 hash=$2 log profile pidfile launcher ca cc start end res kind
    shift 2
    log=$work/chrome-$label.log
    profile=$(mktemp -d "$work/profile.XXXXXX")
    profiles+=("$profile")
    pidfile=$profile/pid
    say ""
    say "== $label"
    start=$(date +%s)
    snapthreads >"$work/t.$label.a"
    ca=$(snapcpu "$profile")
    setsid sh -c 'echo $$ >"$1"; shift; exec timeout --foreground --kill-after=5 45 "$@"' sh "$pidfile" "$chrome" \
        --user-data-dir="$profile" --no-first-run --no-default-browser-check --no-sandbox \
        --disable-extensions --disable-sync --disable-background-networking --disable-component-update \
        --autoplay-policy=no-user-gesture-required --enable-logging=stderr --log-level=0 \
        --window-size=1280,720 "$@" "$page#$hash" >"$log" 2>&1 &
    launcher=$!
    groups+=("$pidfile")
    sleep 5
    snapthreads >"$work/t.$label.b"
    sleep 15
    snapthreads >"$work/t.$label.c"
    cc=$(snapcpu "$profile")
    end=$(date +%s)
    kill -TERM -- "-$(cat "$pidfile" 2>/dev/null)" 2>/dev/null
    wait "$launcher" 2>/dev/null
    say "  flags: ${*:-none}, window 1280x720, started $start, ended $end (epoch seconds)"
    say "  browser cpu: $(awk -v a="$ca" -v b="$cc" -v hz="$hz" -v s="$((end - start))" 'BEGIN {printf "%.1f", 100*(b-a)/(hz*(s?s:1))}')% of a core"
    say "  X server threads over the 15 s of playback:"
    threads_report "$work/t.$label.b" "$work/t.$label.c" 15
    say "  X server, all threads: $(threads_delta "$work/t.$label.b" "$work/t.$label.c" | awk -v hz="$hz" 'BEGIN{t=0} {t+=$1} END {printf "%.1f", 100*t/(hz*15)}')% of a core"
    for kind in VIDEO VRF RAF; do
        res=$(grep -oE "\"($kind)[^\"]*\"" "$log" | tail -1 | tr -d '"')
        [ -n "$res" ] && say "  $res"
    done
    res=$(grep -oE '"FINAL[^"]*"' "$log" | tail -1 | tr -d '"')
    [ -n "$res" ] && say "  $res"
    grep -q 'PLAY failed\|VIDEO error' "$log" && say "  $(grep -m1 'PLAY failed\|VIDEO error' "$log")"
    cp "$log" "$HOME/cbt/drop-$label.log" 2>/dev/null
}

run_gears() {           # $1 label, $2 vblank_mode
    local label=$1 vb=$2 log start end a c
    say ""
    say "== $label"
    log=$work/gears-$label.log
    start=$(date +%s)
    snapthreads >"$work/t.$label.a"
    vblank_mode="$vb" timeout --foreground --kill-after=5 15 glxgears -geometry 1280x720 >"$log" 2>&1 &
    a=$!
    sleep 4
    snapthreads >"$work/t.$label.b"
    sleep 6
    snapthreads >"$work/t.$label.c"
    end=$(date +%s)
    kill -TERM "$a" 2>/dev/null
    wait "$a" 2>/dev/null
    say "  vblank_mode=$vb, 1280x720, started $start, ended $end (epoch seconds)"
    say "  $(grep -oE '[0-9]+ frames in [0-9.]+ seconds = [0-9.]+ FPS' "$log" | tail -1)"
    say "  X server threads over 6 s:"
    threads_report "$work/t.$label.b" "$work/t.$label.c" 6
    say "  X server, all threads: $(threads_delta "$work/t.$label.b" "$work/t.$label.c" | awk -v hz="$hz" 'BEGIN{t=0} {t+=$1} END {printf "%.1f", 100*t/(hz*6)}')% of a core"
}

{
    say "Chrome's dropped frames, measured inside the session - $(date)"
    say "DISPLAY=${DISPLAY:-unset}  X server pid=$XP  threads=$(ls /proc/"$XP"/task | wc -l)  CLK_TCK=$hz"
    say "clip=$clip  page=$page"
    say "cpu pressure: $(cat /proc/pressure/cpu 2>/dev/null | tr '\n' ' ')"
    say "browser: ${chrome:-none}"
    if [ -n "$chrome" ]; then
        if command -v glxgears >/dev/null; then
            run_gears gears-max 0
            run_gears gears-60 1
        else
            say ""; say "== gears: no glxgears (the Present-only control is skipped)"
        fi
        run_chrome hw60 'rate=1&secs=18' --hardware-video-device-path=/dev/kgsl-3d0
        run_chrome hw30 'rate=0.5&secs=18' --hardware-video-device-path=/dev/kgsl-3d0
        run_chrome sw60 'rate=1&secs=18' --disable-accelerated-video-decode
        run_chrome hw60-small 'rate=1&secs=18' --hardware-video-device-path=/dev/kgsl-3d0 --window-size=640,400
    else
        say "no browser found: nothing to play the clip with"
    fi
    say ""
    say "done. Read the server's own counters on the Mac: adb logcat -d | grep LorieNative"
} 2>&1 | tee "$out"

say ""
say "written to $out"
