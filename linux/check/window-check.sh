#!/bin/bash
# What a window has to answer for on this desktop: run it in the Ubuntu desktop's own terminal (a browser window is
# opened and driven; it needs the display, so not over SSH). It installs nothing.
#
#   a) A program that draws its own frame (Chrome, and Electron the same way: a client-side decorated window with
#      _GTK_FRAME_EXTENTS) goes fullscreen when it asks for it itself (F11): the window manager has no frame around it
#      (_NET_FRAME_EXTENTS 0) and the program drops its own shadow insets, so its content is the whole screen.
#   b) The same window fullscreened *by the window manager* (the panel's window menu, Alt+F11, wmctrl) is the whole
#      screen as well: whatever the program keeps drawing as its frame must end up outside the screen, so no strip of
#      the desktop shows around its content and no shadow lies on it.
#
# In both cases what is asserted is the same, and it is what a person sees: the client's content rectangle - its window
# placed and sized without the insets it draws its own frame with - is exactly the screen. A client that keeps its
# insets in the window instead (the bug this check was written for) leaves the desktop visible around its content.
#
# Usage: bash window-check.sh [-v]
set -u

here=$(cd "$(dirname "$0")" && pwd)
probe=$here/xprobe.py
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-window-check.XXXXXX")
verbose=0
[ "${1:-}" = -v ] && verbose=1
failures=0
notes=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi

pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
manual() { echo "MANUAL $*"; }
unmet() { if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else note "$*"; fi; }
evidence() { [ "$verbose" = 1 ] && sed -e 's/^/     /' "$@"; return 0; }

cleanup() {
    [ -n "${chrome_pid:-}" ] && kill "$chrome_pid" 2>/dev/null
    sleep 0.5      # let the browser finish with its profile, or rm finds the directory busy
    rm -rf "$work" 2>/dev/null || true
}
trap cleanup EXIT

if [ -z "${DISPLAY:-}" ]; then
    echo "${red}FAIL${plain} no DISPLAY: run this in the desktop's own terminal"; exit 1
fi
xdpyinfo >/dev/null 2>&1 || { echo "${red}FAIL${plain} the X display $DISPLAY does not answer"; exit 1; }
echo "Checking windows on $DISPLAY of $(hostname), $(date)"
echo

browser=
for candidate in google-chrome-stable google-chrome chromium; do
    [ "$candidate" = chromium ] || [ -x /opt/google/chrome/google-chrome ] || continue
    command -v "$candidate" >/dev/null 2>&1 && { browser=$candidate; break; }
done
[ -n "$browser" ] || unmet "a CSD client to fullscreen: no Chrome on this image (it is the gate's browser)"

# --- the client's content, as the screen shows it ---------------------------------------------------------------
# content = the window's rectangle without the insets it draws its own frame with. Printed as "x y width height",
# relative to the screen; a client that dropped its insets has the window's own rectangle.
content() {     # window-id
    id=$1
    geometry=$(xwininfo -id "$id" 2>/dev/null)
    x=$(printf '%s\n' "$geometry" | sed -n 's/^  Absolute upper-left X:  *//p')
    y=$(printf '%s\n' "$geometry" | sed -n 's/^  Absolute upper-left Y:  *//p')
    w=$(printf '%s\n' "$geometry" | sed -n 's/^  Width:  *//p')
    h=$(printf '%s\n' "$geometry" | sed -n 's/^  Height:  *//p')
    [ -n "$x$y$w$h" ] || { echo "unknown"; return; }
    insets=$(xprop -id "$id" _GTK_FRAME_EXTENTS 2>/dev/null | sed -n 's/.*= //p' | tr -d ' ')
    if [ -n "$insets" ]; then
        left=$(printf '%s\n' "$insets" | cut -d',' -f1)
        right=$(printf '%s\n' "$insets" | cut -d',' -f2)
        top=$(printf '%s\n' "$insets" | cut -d',' -f3)
        bottom=$(printf '%s\n' "$insets" | cut -d',' -f4)
        x=$((x + left)); y=$((y + top))
        w=$((w - left - right)); h=$((h - top - bottom))
    fi
    echo "$x $y $w $h"
}

root_geometry=$(xwininfo -root)
screen_w=$(printf '%s\n' "$root_geometry" | sed -n 's/^  Width:  *//p')
screen_h=$(printf '%s\n' "$root_geometry" | sed -n 's/^  Height:  *//p')

same_as_screen() {  # "x y w h"
    [ "$1" = "0 0 $screen_w $screen_h" ]
}

chrome_window() {   # the browser's toplevel: the managed window whose class Chrome set
    command -v xprop >/dev/null 2>&1 || return 1
    for id in $(xprop -root _NET_CLIENT_LIST 2>/dev/null | sed 's/.*#//; s/,//g'); do
        case "$(xprop -id "$id" WM_CLASS 2>/dev/null)" in
            *hrome*) printf '%s\n' "$id"; return 0 ;;
        esac
    done
    return 1
}

start_client() {
    "$browser" --no-sandbox --user-data-dir="$work/profile" --no-first-run --no-default-browser-check \
        --window-position=20,20 --window-size="$((screen_w - 80)),$((screen_h - 120))" \
        about:blank >"$work/browser.log" 2>&1 &
    chrome_pid=$!
    window=
    for i in $(seq 1 60); do
        window=$(chrome_window) && break
        sleep 0.5
    done
    [ -n "${window:-}" ]
}

state_has_fullscreen() {    # window-id
    xprop -id "$1" _NET_WM_STATE 2>/dev/null | grep -q _NET_WM_STATE_FULLSCREEN
}

no_wm_frame() {             # window-id: the WM adds no frame of its own (0, 0, 0, 0)
    extents=$(xprop -id "$1" _NET_FRAME_EXTENTS 2>/dev/null | sed -n 's/.*= //p' | tr -d ' ,')
    [ -z "$extents" ] || [ "$extents" = "0000" ]
}

wait_content() {            # window-id: waits for the content rectangle to be the screen; prints the last attempt
    for i in $(seq 1 30); do
        now=$(content "$1")
        same_as_screen "$now" && { printf '%s\n' "$now"; return 0; }
        sleep 0.2
    done
    printf '%s\n' "${now:-unknown}"
    return 1
}

# --- a) the program fullscreens itself (F11) ---------------------------------------------------------------------
if [ -n "$browser" ]; then
    if ! start_client; then
        fail "a) no Chrome window appeared: $(head -2 "$work/browser.log" | tr '\n' ' ')"
    else
        printf '%s\n' "window $window" >"$work/a.log"
        python3 "$probe" activate "$window" >/dev/null 2>&1
        sleep 0.5
        state_before=$(xprop -id "$window" _NET_WM_STATE 2>/dev/null)
        python3 "$probe" key F11 >/dev/null 2>&1 || fail "a) F11 could not be sent to the browser"
        full=0
        for i in $(seq 1 40); do
            state_has_fullscreen "$window" && { full=1; break; }
            sleep 0.25
        done
        {
            printf 'before: %s\n' "$state_before"
            printf 'after:  %s\n' "$(xprop -id "$window" _NET_WM_STATE 2>/dev/null)"
            printf 'insets: %s\n' "$(xprop -id "$window" _GTK_FRAME_EXTENTS 2>/dev/null)"
            printf 'window: %s\n' "$(xwininfo -id "$window" | sed -n 's/^  \(Absolute upper-left [XY]\|Width\|Height\):  */\1 /p' | tr '\n' ' ')"
        } >"$work/a.state"
        if [ "$full" != 1 ]; then
            fail "a) F11 did not put the browser fullscreen: the WM never saw the request"
        elif ! no_wm_frame "$window"; then
            fail "a) the fullscreen browser has a window manager frame: $(xprop -id "$window" _NET_FRAME_EXTENTS)"
        elif got=$(wait_content "$window"); then
            pass "a) F11: the browser asked, the WM put it fullscreen and its content is the whole ${screen_w}x${screen_h} screen ($(xprop -id "$window" _GTK_FRAME_EXTENTS 2>/dev/null | grep -q '=' && echo 'it dropped its own frame insets' || echo 'no frame insets'))"
        else
            fail "a) the fullscreen browser's content is '$got', not the whole ${screen_w}x${screen_h} screen: it still insets its window for a frame it no longer draws"
        fi
        evidence "$work/a.state"
        python3 "$probe" key F11 >/dev/null 2>&1      # back to a window, for b)
        for i in $(seq 1 40); do state_has_fullscreen "$window" || break; sleep 0.25; done
        sleep 1

        # --- b) the WM fullscreens it (the panel's window menu, Alt+F11, wmctrl) ---------------------------------
        python3 "$probe" fullscreen "$window" add >/dev/null 2>&1
        full=0
        for i in $(seq 1 40); do
            state_has_fullscreen "$window" && { full=1; break; }
            sleep 0.25
        done
        {
            printf 'wm fullscreen: %s\n' "$(xprop -id "$window" _NET_WM_STATE 2>/dev/null)"
            printf 'insets: %s\n' "$(xprop -id "$window" _GTK_FRAME_EXTENTS 2>/dev/null)"
            printf 'window: %s\n' "$(xwininfo -id "$window" | sed -n 's/^  \(Absolute upper-left [XY]\|Width\|Height\):  */\1 /p' | tr '\n' ' ')"
            printf 'content: %s\n' "$(content "$window")"
        } >"$work/b.state"
        if [ "$full" != 1 ]; then
            fail "b) the WM did not fullscreen the window it was asked to"
        elif ! no_wm_frame "$window"; then
            fail "b) the WM's fullscreen has a frame around it: $(xprop -id "$window" _NET_FRAME_EXTENTS)"
        elif got=$(wait_content "$window"); then
            pass "b) the WM's fullscreen: the content is the whole ${screen_w}x${screen_h} screen, nothing of the client's frame or the desktop is on it"
        else
            fail "b) the WM's fullscreen left the client's content '$got', not the whole ${screen_w}x${screen_h} screen: its own frame insets are still inside the screen (a strip of the desktop shows around it and its shadow lies on it)"
        fi
        evidence "$work/b.state"
        python3 "$probe" fullscreen "$window" remove >/dev/null 2>&1
    fi
fi

# --- what only a person can judge -------------------------------------------------------------------------------
manual window/fullscreen "a person sees the borderless fullscreen (F11 on a page and a video, then Esc) and the same window fullscreened from the panel's window menu, edge to edge on the phone's screen"

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All window checks passed.${plain} $notes note(s)."
else
    echo "${red}$failures window check(s) failed.${plain} $notes note(s)."
fi
exit "$failures"
