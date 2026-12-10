#!/bin/bash
# The 1.0 gate: every area's must-haves as one command, in the desktop's own terminal.
#
#   linux/check/all.sh                 # the gate: the test tools are installed first, then every area, one table
#   linux/check/all.sh --long          # and audio's ten-minute load test and lifecycle's one-hour soak
#   XDESK_CHECK_TIMEOUT=900 linux/check/all.sh   # seconds per area (400 by default, 1800 with --long)
#
# The areas, in this order: the two browsers headless, the microphone and the cameras as the browsers see them, the
# display, the phone's video decode, the network, storage, input, devices, windows (a fullscreen client that draws its
# own frame), Burrow, audio, the lifecycle's guest-side items, and Steam. Each area is the check script that owns it, run
# the way it runs by hand, under a timeout; its output is printed as it comes and kept in full in ~/xdesk-gate-<time>.log.
#
# A verdict is worth something only when every assertion actually ran, so:
#   - the test tools the areas need are installed here, from one list (apt; what was installed is appended to
#     ~/.xdesk-test-pkgs). A tool still missing after that - or one that is a property of the image under test (Chrome,
#     Firefox, ip, ss, the portal) - stops the gate: no area is run on a phone where it would only print NOTEs.
#   - an area that printed no PASS at all is a FAIL ("nothing was asserted"), and so is a timeout.
#   - what only a human can judge (a picture's colour, sound by ear, a gesture) is printed by the area as a MANUAL
#     line and is not counted as PASS here: the table says "not verified".
# Exit: 0 every area held and nothing is left to a human; 1 a FAIL; 3 the automated checks held but something is
# still unverified (a human's eyes or ears, the vendor session, a Mac at the other end) - not a 1.0 verdict.
#
# It changes state on purpose, like the checks it runs: it installs the test tools, starts and kills the desktop,
# presses the power button. It needs a display, which is why it runs in the desktop's terminal, not over SSH.
set -u

long=0
for arg in "$@"; do
    case "$arg" in
        --long) long=1 ;;
        -h|--help) sed -n '2,26p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option $arg (see --help)" >&2; exit 2 ;;
    esac
done

root=$(cd "$(dirname "$0")/.." && pwd)   # linux/: the checks run from here, as they do by hand
limit=${XDESK_CHECK_TIMEOUT:-400}
[ "$long" = 1 ] && [ -z "${XDESK_CHECK_TIMEOUT:-}" ] && limit=1800
log=$HOME/xdesk-gate-$(date +%Y%m%d-%H%M%S).log
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
rows=()
fails=0
manuals=0

# Every check turns its own "tool missing" into a FAIL when this is set: a check that skips its own assertion proves
# nothing, and the suite has installed what it needs before the first area starts.
export XDESK_CHECK_GATE=1

say() { printf '%s\n' "$@" | tee -a "$log"; }

# ---- the test tools, in one place -------------------------------------------------------------------------------
# pkgs: what the areas need and the suite may install (pure test tools; nothing the product must ship).
# wants: every command an area calls. One that is not in pkgs belongs to the image under test, so its absence is a
# FAIL - installing it would hide the very thing the area asserts.
pkgs="v4l-utils ffmpeg vainfo mpv vlc mesa-utils x11-utils x11-xserver-utils libglib2.0-bin pulseaudio-utils
      pipewire-bin procps gcc perl-base curl python3-gi
      libx11-dev libxtst-dev libxrender-dev libxcomposite-dev libxdamage-dev libgl-dev"
wants="v4l2-ctl ffmpeg vainfo mpv vlc es2_info eglinfo glxinfo pactl pw-dump pw-top pw-cat pacat parec paplay
       xprop xwininfo xdpyinfo xrandr xmodmap gdbus gio ip ss curl ldd ldconfig od gcc perl python3 pgrep
       dpkg apt-get sudo firefox google-chrome-stable"

as_root() { if [ "$(id -u)" = 0 ]; then "$@"; else sudo -n "$@"; fi; }

echo "xdesk 1.0 gate, $(date)" | tee "$log"
say "log: $log"

todo=""
for p in $pkgs; do dpkg -s "$p" >/dev/null 2>&1 || todo="$todo $p"; done
if [ -n "$todo" ]; then
    say "test tools: installing$todo"
    # shellcheck disable=SC2086 # the list is meant to be split
    if ! as_root env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $todo >>"$log" 2>&1; then
        say "  apt-get failed, retrying after an update (its output is in the log)"
        as_root apt-get update >>"$log" 2>&1
        # shellcheck disable=SC2086
        as_root env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $todo >>"$log" 2>&1 || true
    fi
    for p in $todo; do
        dpkg -s "$p" >/dev/null 2>&1 &&
            printf '%s %s %s\n' "$p" "$(dpkg-query -W -f='${Version}' "$p" 2>/dev/null)" "$(date -Is)" >>"$HOME/.xdesk-test-pkgs"
    done
else
    say "test tools: all present"
fi

missing=""
for c in $wants; do command -v "$c" >/dev/null 2>&1 || missing="$missing $c"; done
if [ -n "$missing" ]; then
    say ""
    say "FAIL tools:$missing"
    say "  the areas that need them would verify nothing, so the gate stops here: install the package that carries"
    say "  each one (the test tools are the 'pkgs' list in linux/check/all.sh) or fix the image that lacks it."
    exit 1
fi
if [ -z "${DISPLAY:-}" ]; then
    say ""
    say "FAIL no DISPLAY: run the gate in the desktop's own terminal (right-click the desktop, Open Terminal)."
    say "  Over SSH the display, input and devices areas can only skip, which is not a verdict."
    exit 1
fi

# ---- the test assets the video areas play -----------------------------------------------------------------------
# Part of the suite, not of a phone's home: a freshly imaged phone has neither, and an area that fails for a missing
# file says nothing about the product.
mkdir -p "$HOME/cbt"
[ -r "$HOME/cbt/t.html" ] || cp "$root/hwvideo/t.html" "$HOME/cbt/t.html"
if [ ! -r "$HOME/cbt/v.mp4" ]; then
    say "test asset: making ~/cbt/v.mp4 (1080p H.264, 60 fps, 10 s)"
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=1920x1080:rate=60 -t 10 \
        -c:v libx264 -profile:v high -pix_fmt yuv420p -movflags +faststart -y "$HOME/cbt/v.mp4" >>"$log" 2>&1
fi
if [ ! -s "$HOME/cbt/v.mp4" ] || [ ! -s "$HOME/cbt/t.html" ]; then
    say "FAIL test assets: ~/cbt/v.mp4 and ~/cbt/t.html are needed by the display and video areas (ffmpeg wrote no clip)"
    exit 1
fi

# ---- the areas ---------------------------------------------------------------------------------------------------
# area <name> <command...>: run it under the timeout, its output live in the log and on the screen, one table row.
# The row is FAIL on any FAIL line or a non-zero exit (a timeout included), FAIL when the area asserted nothing at
# all, MANUAL when it held but counted items only a human can judge, PASS otherwise.
area() {
    local name=$1 out rc first clean passes cheap manual_n
    shift
    out=$work/${name//[^a-z0-9]/_}.out
    printf '\n######## %s (%ss at most)\n' "$name" "$limit" | tee -a "$log"
    timeout "$limit" "$@" </dev/null 2>&1 | tee -a "$log" | tee "$out"
    rc=${PIPESTATUS[0]}
    clean=$(sed 's/\x1b\[[0-9;]*m//g' "$out")
    first=$(printf '%s\n' "$clean" | grep -m1 -E '^FAIL')
    passes=$(printf '%s\n' "$clean" | grep -c -E '^PASS')
    cheap=$(printf '%s\n' "$clean" | grep -c -E '^FAIL')
    manual_n=$(printf '%s\n' "$clean" | grep -c -E '^MANUAL')
    if [ "$rc" -eq 124 ]; then
        first="no verdict in ${limit}s: the check was killed"
    elif [ -z "$first" ] && [ "$rc" -ne 0 ]; then
        first=$(printf '%s\n' "$clean" | grep -v '^[[:space:]]*$' | tail -1)
    fi
    if [ -n "$first" ] || [ "$cheap" -gt 0 ] || [ "$rc" -ne 0 ]; then
        rows+=("$(printf '%-10s %-6s %s' "$name" FAIL "${first:0:100} (exit $rc)")")
        fails=$((fails + 1))
    elif [ "$passes" -eq 0 ]; then
        rows+=("$(printf '%-10s %-6s %s' "$name" FAIL "nothing was asserted: 0 PASS, $manual_n MANUAL (exit 0)")")
        fails=$((fails + 1))
    elif [ "$manual_n" -gt 0 ]; then
        rows+=("$(printf '%-10s %-6s %s' "$name" MANUAL "$(printf '%s\n' "$clean" | grep -m1 -E '^MANUAL' | cut -c8-96)")")
        manuals=$((manuals + 1))
    else
        rows+=("$(printf '%-10s %-6s %s' "$name" PASS '')")
    fi
}

# manual <name> <what>: an area the suite cannot run at all (a Mac at the other end, an APK install, a human's eyes).
manual() {
    local name=$1
    shift
    say ""
    say "MANUAL $name: $*"
    rows+=("$(printf '%-10s %-6s %s' "$name" MANUAL "${*:1:100}")")
    manuals=$((manuals + 1))
}

cd "$root" || exit 2
say ""

area browsers bash check/browsers-check.sh
area media bash check/media-check.sh
area display bash check/display-check.sh
area video bash hwvideo/phone-check.sh
area network bash check/network-check.sh
area storage bash check/storage-check.sh
area input bash check/input-check.sh
area devices bash check/devices-check.sh
area window bash check/window-check.sh
area corners bash check/corners-check.sh
area burrow bash check/burrow-check.sh
# shellcheck disable=SC2046 # one optional argument
area audio bash check/audio-check.sh $( [ "$long" = 1 ] && echo --long )
# The lifecycle's Android side needs adb, which the guest cannot reach: with a phone attached the gate runs the whole
# check from here, and without one only its guest items (the rest is MANUAL, not PASS).
if command -v adb >/dev/null 2>&1 &&
        adb -s "${XDESK_SERIAL:-100.87.29.44:5555}" get-state >/dev/null 2>&1; then
    # shellcheck disable=SC2046
    area lifecycle bash check/lifecycle-check.sh $( [ "$long" = 1 ] && echo "--soak 60" )
else
    area lifecycle bash check/lifecycle-check.sh --guest
fi
area steam bash check/steam-check.sh
# The shapes Steam's own windows need: a transparent popup composited instead of a black box, and the EWMH requests a
# window without WM decorations makes (round 79: a CSD window that cannot be dragged or made fullscreen).
area steamui bash check/steamui-check.sh

manual install "needs adb and an APK: linux/check/install-check.sh --fresh (fresh install, resume, update, reset)"
manual macshare "needs a Mac and adb from a computer: linux/check/macshare-check.sh (log-driven, 10 must-haves)"

echo
say "$(printf '%-10s %-6s %s' check result 'first FAIL / what is left to a human')"
say "${rows[@]}"
say ""
if [ "$fails" -gt 0 ]; then
    say "FAIL — $fails of ${#rows[@]} areas did not hold (full log: $log)."
    exit 1
fi
if [ "$manuals" -gt 0 ]; then
    say "MANUAL — every automated assertion held, $manuals area(s) still need a human or a second session:"
    say "         the MANUAL lines above say what to do (linux/check/README.md). Not a 1.0 verdict yet."
    exit 3
fi
say "PASS — every area of the 1.0 bar held, and nothing was left to a human."
exit 0
