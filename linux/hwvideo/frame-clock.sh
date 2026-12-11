#!/bin/bash
# The phone's frame clock, measured three ways at once: the one run that says which of them the desktop follows.
#
#   bash ~/cbt/frame-clock.sh          # writes ~/cbt/frame-clock.txt and prints the same thing
#
# Run it in the desktop's own terminal (it needs DISPLAY and the session's environment). It changes nothing,
# installs nothing, and writes only to ~/cbt and a temporary directory; the browser run uses a throwaway
# profile. `xvidtune` is used when the phone has it and skipped when it does not - nothing is installed for it.
#
# X takes one tick per X frame from the phone's vsync callbacks and hands Present the vsync time and the counter
# of the last one (lorie/src/main/cpp/lorie/InitOutput.c). Chrome's begin-frame clock is built from two separate
# things, and a clock that runs at 56.5 Hz instead of 60 can be either:
#
#   the RandR mode   XrandrIntervalOnlyVSyncProvider is always preferred on X11 and takes its interval from
#                    dotClock/(hTotal*vTotal) of the mode the screen is in - nothing else. Four numbers that
#                    do not multiply out to the rate the app asked for give every client the wrong interval.
#   the UST/MSC pair  GLX_OML_sync_control / Present: the time of the vblank the counter counts, and the counter.
#                    A pair whose time moves while the counter stands still walks a client's timebase every
#                    frame.
#
# So: what the mode's own numbers imply, what a GLX client reads back a hundred times, and what the compositor
# actually achieves - plus the X server's five-second counters, which are on logcat, not on stderr. Each section
# prints its epoch seconds for that:
#
#   adb logcat -d | grep -E 'LorieNative.*(frame clock|frames in)'
#
# The lines to expect per five seconds, and what they mean:
#
#   frame clock: N callbacks ... M ticks ... on a 60 Hz screen   the callbacks the looper delivered, the ticks
#                                                                 taken, and the interval of each
#   N frames in 5.0 seconds = X FPS                              presents the server finished
set -u

cbt=${CBT:-$HOME/cbt}
out=${1:-$cbt/frame-clock.txt}
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-frame-clock.XXXXXX")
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
    for pid in $(pgrep -f 'xdesx-frame-clock\.' 2>/dev/null); do kill -KILL "$pid" 2>/dev/null; done
    [ ${#profiles[@]} -gt 0 ] && rm -rf "${profiles[@]}"
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

say() { printf '%s\n' "$*"; }

# ---- the X server process (the 5-second lines are attributed to it on the Mac) -----------------------------------
XP=
for p in /proc/[0-9]*; do
    [ -r "$p/cmdline" ] || continue
    case $(tr '\0' ' ' <"$p/cmdline" 2>/dev/null) in
        *xdesx-x11*) XP=${p#/proc/}; break;;
    esac
done

# the rate the mode's own numbers imply, from the "xrandr --verbose" block of the mode in force
mode_rate() {   # $1: file
    awk '
        function after(key,   i) { for (i = 1; i < NF; i++) if ($i == key) return $(i + 1); return "" }
        /^Screen / { print "  " $0; next }
        /connected/ && !shown++ { print "  " $0; next }
        /\*current/ {
            current = 1; name = $1
            for (i = 1; i <= NF; i++) if ($i ~ /MHz$|GHz$|KHz$/) clock = $i
            print "  mode " name ", dot clock " (clock == "" ? "not given" : clock)
            next
        }
        current && $1 == "h:" { htotal = after("total"); hclock = after("clock") }
        current && $1 == "v:" {
            vtotal = after("total"); vclock = after("clock")
            if (clock != "") {
                dot = clock; unit = substr(dot, length(dot) - 2)
                sub(/[A-Za-z]+$/, "", dot)
                mhz = dot + 0
                if (unit == "GHz") mhz *= 1000; else if (unit == "KHz") mhz /= 1000
                if (htotal + 0 > 0 && vtotal + 0 > 0)
                    printf "  dotClock/(hTotal*vTotal) = %.3f MHz / (%s x %s) = %.3f Hz\n",
                           mhz, htotal, vtotal, mhz * 1e6 / (htotal * vtotal)
            }
            if (vclock != "") print "  the mode line xrandr prints for it: " vclock
            current = 0
        }
    ' "$1"
}

# ---- one Chrome run, for the clocks the page itself keeps -------------------------------------------------------
run_chrome() {
    local log=$work/chrome.log profile pidfile launcher start end line
    profile=$(mktemp -d "$work/profile.XXXXXX")
    profiles+=("$profile")
    pidfile=$profile/pid
    start=$(date +%s)
    say "  started $start (epoch seconds), 1280x720, drop.html#rate=1&secs=15"
    setsid sh -c 'echo $$ >"$1"; shift; exec timeout --foreground --kill-after=5 40 "$@"' sh "$pidfile" "$chrome" \
        --user-data-dir="$profile" --no-first-run --no-default-browser-check --no-sandbox \
        --disable-extensions --disable-sync --disable-background-networking --disable-component-update \
        --autoplay-policy=no-user-gesture-required --enable-logging=stderr --log-level=0 \
        --window-size=1280,720 "file://$cbt/drop.html#rate=1&secs=15" >"$log" 2>&1 &
    launcher=$!
    groups+=("$pidfile")
    sleep 20
    end=$(date +%s)
    kill -TERM -- "-$(cat "$pidfile" 2>/dev/null)" 2>/dev/null
    wait "$launcher" 2>/dev/null
    while read -r line; do say "  $line"; done < <(grep -oE '"(RAF|VRF|VIDEO|FINAL)[^"]*"' "$log" | tr -d '"' | tail -8)
    grep -q 'PLAY failed\|VIDEO error' "$log" && say "  $(grep -m1 'PLAY failed\|VIDEO error' "$log")"
    say "  ended $end (epoch seconds)"
    cp "$log" "$cbt/frame-clock-chrome.log" 2>/dev/null
}

{
    say "The phone's frame clock - $(date)"
    say "DISPLAY=${DISPLAY:-unset}  X server pid=${XP:-not found}"
    say "cpu pressure: $(cat /proc/pressure/cpu 2>/dev/null | tr '\n' ' ')"
    say ""
    say "== the mode in force: what the RandR numbers imply (Chrome's interval comes from exactly this)"
    if command -v xrandr >/dev/null; then
        xrandr --current --verbose >"$cbt/frame-clock-xrandr.txt" 2>&1
        mode_rate "$cbt/frame-clock-xrandr.txt"
        grep -q '\*current' "$cbt/frame-clock-xrandr.txt" || say "  (xrandr named no current mode - see that file)"
        say "  $(xprop -root _XDESX_FRAME_CAP 2>/dev/null || echo '_XDESX_FRAME_CAP: not on the root')"
        say "  the whole of xrandr --current --verbose: $cbt/frame-clock-xrandr.txt"
    else
        say "  no xrandr"
    fi
    say ""
    say "== the same mode as XFree86-VidMode reports it"
    if command -v xvidtune >/dev/null; then
        xvidtune -show 2>&1 | sed -e 's/^/  /'
    else
        say "  no xvidtune (not installed: skipped, not installed here)"
    fi
    say ""
    say "== glXGetSyncValuesOML x100: the UST/MSC pair a GLX client reads back"
    if [ ! -x "$cbt/oml-probe" ] || [ "$cbt/frame-clock-oml.c" -nt "$cbt/oml-probe" ]; then
        if command -v cc >/dev/null; then
            if cc -O2 -o "$cbt/oml-probe" "$cbt/frame-clock-oml.c" -lX11 -ldl 2>"$work/build.txt"; then
                say "  built $cbt/oml-probe"
            else
                say "  the probe did not build:"
                sed -e 's/^/    /' "$work/build.txt"
            fi
        else
            say "  no cc on this system: the probe is not built"
        fi
    fi
    if [ -x "$cbt/oml-probe" ]; then
        "$cbt/oml-probe" 100 2>&1 | sed -e 's/^/  /'
    fi
    say ""
    say "== chrome: the compositor's clock (RAF) and the frames that reached the screen (VRF)"
    chrome=$(command -v google-chrome-stable || command -v google-chrome || command -v chromium || true)
    if [ -z "$chrome" ]; then
        say "  no browser found"
    elif [ ! -r "$cbt/drop.html" ]; then
        say "  no $cbt/drop.html: copy drop.html next to this script"
    else
        run_chrome
    fi
    say ""
    say "done. The server's own five-second lines, on the Mac:"
    say "  adb logcat -d | grep -E 'LorieNative.*(frame clock|frames in)'"
    say ""
    say "How to read this:"
    say "  dotClock/(hTotal*vTotal) below the rate the desktop is capped at -> the mode is the wrong interval, and"
    say "    every client gets it: the mode line is the fix."
    say "  the mode right, but the OML interval off, or one MSC seen with two USTs -> the clock the server hands"
    say "    out is the problem, not the mode."
    say "  both right, and the logcat tick interval above the screen's own -> the callbacks the looper delivers:"
    say "    the tick grid's line says how many it saw."
} 2>&1 | tee "$out"

say ""
say "written to $out"
